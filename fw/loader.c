// loader.c - the UART boot loader. It runs on core 0 from boot RAM, receives a program over the
// UART, checks it, and starts it on all four cores. docs/uart-loader.md describes the protocol;
// scripts/send_image.py is the other end.
//
// The main loop polls. pump() takes the bytes that have arrived and puts frames together,
// dispatch() acts on a complete frame, timers() handles timeouts, and post_chunk() checks the
// received program a piece at a time, so that the UART is never left alone for long.
//
// The program is stored through the D-cache, but instructions are fetched from DDR3. So before
// the loader reports the program good, it empties the D-cache (evict.c).
#include "uart.h"
#include "cycles.h"
#include "evict.h"

// ---------------------------------------------------------------- constants
// The core clock, for the timeouts: build with -DCLK_HZ=<the real clock>. A simulation can set
// it much lower to make the timeouts short.
#ifndef CLK_HZ
#define CLK_HZ            75000000ull
#endif
#define T_BYTE_CYC        (CLK_HZ / 10ull)          /* 100 ms: longest pause inside a frame */
#define T_LAUNCH_CYC      (CLK_HZ)                  /* 1 s: silence before the program starts */
#define T_IDLE_CYC        (2ull * CLK_HZ)           /* 2 s: longest wait for the next frame */
#define T_SVC_CYC         (CLK_HZ / 100ull)         /* 10 ms: see main() */
#define DRAIN_SILENCE_CYC (CLK_HZ / 10ull)          /* 100 ms: see DRAIN below */

#define FRAME_START   0xA5u
// frame types
#define T_HDR         0x01u
#define T_DATA        0x02u
#define T_STAT        0x03u
#define T_LAUNCH      0x04u
// replies
#define ACK_B         0x06u
#define NAK_B         0x15u
#define STAT_B        0x52u
#define STAT_BUSY     0x42u
#define STAT_OK       0x06u
#define STAT_FAIL     0x15u

#define MAGIC         0x524D4331u                   /* "RMC1" */
#define L_MAX         0x01000000u                   /* 16 MiB */
#define DDR_LO        0x40000000u
#define DDR_HI        0x50000000u
#define LEN_MAX_PAYLOAD 1024u

#define UART_DATA_R  (*(volatile unsigned int *)0xF0000000u)
#define UART_STAT_R  (*(volatile unsigned int *)0xF0000004u)
#define STAT_TXFULL  (1u << 0)
#define STAT_RXEMPTY (1u << 1)
#define STAT_TXIDLE  (1u << 2)
#define STAT_RXOVF   (1u << 3)   /* bytes were lost; only with the chip's 2 KiB receive FIFO */

#define CALIB_STATUS (*(volatile unsigned int *)0xF0000184u)  /* bit 0: DDR3 is ready */
// Core h's software interrupt request.
#define MSIP(h)      (*(volatile unsigned int *)(0xF0000300u + 4u * (h)))
#define CALIB_TIMEOUT_CYC (2ull * CLK_HZ)

// In boot RAM (link.ld). __boot_loadcyc_lo/hi: the cycles from the accepted header to the
// verified program, kept there for a later look.
extern volatile unsigned int __boot_entry;
extern volatile unsigned int __boot_loadcyc_lo, __boot_loadcyc_hi;

// ---------------------------------------------------------------- CRC-32
// The same CRC as zlib's. Callers start with 0xFFFFFFFF and invert the result.
static unsigned int crc_tab[256];

static void crc_init(void)
{
    unsigned int i, j, c;
    for (i = 0; i < 256u; i++) {
        c = i;
        for (j = 0; j < 8u; j++)
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        crc_tab[i] = c;
    }
}

static inline unsigned int crc_step(unsigned int crc, unsigned char b)
{
    return crc_tab[(crc ^ b) & 0xFFu] ^ (crc >> 8);
}

// ---------------------------------------------------------------- states
// HUNTING         waiting for a header
// TRANSFER        receiving the program
// POST            all of it received; checking it and emptying the D-cache
// VERIFIED, FAIL  the result of the check, kept for 2 s after the host last asked
// LAUNCH_PENDING  told to start the program. Waits for 1 s of silence first, so that if the
//                 host repeats the command, the program does not get it as input.
// DRAIN           ignoring everything until the line has been silent for 100 ms; then back to
//                 the state in drain_sigma
// OVF_DEAD        bytes were lost: ignoring everything until reset
enum state {
    ST_HUNTING, ST_TRANSFER, ST_POST, ST_VERIFIED, ST_FAIL,
    ST_LAUNCH_PENDING, ST_DRAIN, ST_OVF_DEAD
};

// The frame being received, byte by byte.
enum pstate { P_IDLE, P_TYPE, P_SEQ, P_LEN0, P_LEN1, P_PAYLOAD, P_CRC };

static struct {
    enum pstate ps;
    unsigned char  type, seq;
    unsigned int   len, got;         /* payload bytes expected / received */
    unsigned char  payload[LEN_MAX_PAYLOAD];
    unsigned int   crc_got, crc_calc, crc_bytes;
    unsigned long long tbyte_dl;     /* deadline for the next byte */
} pf;

static enum state st;
static enum state drain_sigma;
static unsigned long long drain_dl;  /* end of DRAIN */
static unsigned long long idle_dl;   /* deadline for the next frame; 0 = none */
static unsigned long long launch_dl; /* when to start the program; 0 = never */

// The header of the program being received, the last frame accepted, and the bytes so far.
static unsigned int h_length, h_base, h_entry, h_crc;
static unsigned char last_type;
static unsigned char last_seq;
static unsigned int  cum;

static unsigned long long t_hdr_accept;   /* when the header was accepted */

// How far POST has got.
static unsigned int post_crc, post_idx, post_hdr_done, post_evict_done;
static unsigned int post_evict_idx, post_span;

// ------------------------------------------------------------- tiny helpers
static inline unsigned long long now(void) { return rdcycle64(); }

/* a signed difference, so it would survive the counter wrapping */
static inline int expired(unsigned long long t, unsigned long long deadline)
{
    return (long long)(t - deadline) >= 0;
}

// Two-byte reply. The caller has just checked that no bytes were lost.
static void tx2(unsigned char a, unsigned char b)
{
    uart_putc((char)a);
    uart_putc((char)b);
}

static void parser_reset(void)
{
    pf.ps = P_IDLE;
}

static void arm_idle(void)   { idle_dl = now() + T_IDLE_CYC; }

// Errors come in four classes:
// a) A frame with a bad CRC. Ask for it again (in pump).
// b) A malformed or cut-off frame. Wait for silence and carry on; the host sends it again.
// c) The transfer has gone wrong. Say why, wait for silence and start over.
// d) Bytes were lost. Say so once and do nothing more until reset.

// Class d.
static void enter_ovf_dead(void)
{
    st = ST_OVF_DEAD;
    idle_dl = 0; launch_dl = 0; drain_dl = 0;
    parser_reset();
    uart_puts("RSN=ovf\n");
}

// Returns 1 if bytes have been lost.
static int ovf_check(void)
{
    if (st == ST_OVF_DEAD) return 1;
    if (UART_STAT_R & STAT_RXOVF) { enter_ovf_dead(); return 1; }
    return 0;
}

// Class c.
static void abort_c(const char *token)
{
    uart_puts("RSN=");
    uart_puts(token);
    uart_putc('\n');
    cum = 0; last_type = 0; last_seq = 0;
    h_length = h_base = h_entry = h_crc = 0;
    idle_dl = 0;
    parser_reset();
    drain_sigma = ST_HUNTING;
    drain_dl = now() + DRAIN_SILENCE_CYC;
    st = ST_DRAIN;
}

// Class b.
static void drain_b(void)
{
    parser_reset();
    drain_sigma = st;
    drain_dl = now() + DRAIN_SILENCE_CYC;
    st = ST_DRAIN;
}

// A good header starts a new transfer, whatever was going on.
static void hdr_restart(unsigned int len, unsigned int base,
                        unsigned int entry, unsigned int crc)
{
    h_length = len; h_base = base; h_entry = entry; h_crc = crc;
    cum = 0;
    last_type = T_HDR; last_seq = 0;
    t_hdr_accept = now();
    launch_dl = 0;
    st = ST_TRANSFER;
    arm_idle();
    tx2(ACK_B, 0x00u);
}

// Everything has arrived. The image CRC covers the first four header words, then the program.
static void enter_post(void)
{
    unsigned int i, f;
    unsigned int fields[4];
    fields[0] = MAGIC; fields[1] = h_length; fields[2] = h_base; fields[3] = h_entry;
    post_crc = 0xFFFFFFFFu;
    for (f = 0; f < 4u; f++)
        for (i = 0; i < 4u; i++)
            post_crc = crc_step(post_crc, (unsigned char)(fields[f] >> (8u * i)));
    post_idx = 0;
    post_hdr_done = 1;
    post_evict_done = 0;
    post_evict_idx = 0;
    post_span = evict_pick_span(h_base, h_length);
    idle_dl = 0;
    st = ST_POST;
}

// The check is done. It also runs during DRAIN, and then the result takes effect afterwards.
static void post_outcome(enum state outcome)
{
    if (st == ST_DRAIN) drain_sigma = outcome;
    else st = outcome;
    arm_idle();
}

// The program is good: note how long the load took.
static void verify_pass(void)
{
    unsigned long long d = now() - t_hdr_accept;
    __boot_loadcyc_lo = (unsigned int)d;
    __boot_loadcyc_hi = (unsigned int)(d >> 32);
    post_outcome(ST_VERIFIED);
}

// ---------------------------------------------------------- frame dispatch
// Act on a complete frame with a good CRC.
static void dispatch(void)
{
    unsigned char ty = pf.type, sq = pf.seq;
    unsigned int  ln = pf.len;

    if (ovf_check()) return;

    /* ---- header ---- */
    if (ty == T_HDR) {
        if (sq != 0u) {
            if (st == ST_TRANSFER) { abort_c("gap"); return; }
            return;
        }
        if (ln == 20u) {
            unsigned int m, l, b, e, c;
            m = (unsigned int)pf.payload[0]  | ((unsigned int)pf.payload[1] << 8)
              | ((unsigned int)pf.payload[2] << 16) | ((unsigned int)pf.payload[3] << 24);
            l = (unsigned int)pf.payload[4]  | ((unsigned int)pf.payload[5] << 8)
              | ((unsigned int)pf.payload[6] << 16) | ((unsigned int)pf.payload[7] << 24);
            b = (unsigned int)pf.payload[8]  | ((unsigned int)pf.payload[9] << 8)
              | ((unsigned int)pf.payload[10] << 16) | ((unsigned int)pf.payload[11] << 24);
            e = (unsigned int)pf.payload[12] | ((unsigned int)pf.payload[13] << 8)
              | ((unsigned int)pf.payload[14] << 16) | ((unsigned int)pf.payload[15] << 24);
            c = (unsigned int)pf.payload[16] | ((unsigned int)pf.payload[17] << 8)
              | ((unsigned int)pf.payload[18] << 16) | ((unsigned int)pf.payload[19] << 24);
            if (m == MAGIC && l >= 1u && l <= L_MAX &&
                b >= DDR_LO && b <= (DDR_HI - l) &&
                (e & 3u) == 0u && e >= b && e < b + l) {
                hdr_restart(l, b, e, c);
                return;
            }
        }
        /* a bad header */
        if (st == ST_TRANSFER) { abort_c("hdr"); return; }
        if (st == ST_HUNTING) {
            uart_puts("RSN=hdr\n");
            parser_reset();
            drain_sigma = ST_HUNTING;
            drain_dl = now() + DRAIN_SILENCE_CYC;
            st = ST_DRAIN;
            return;
        }
        return;
    }

    /* ---- data ---- */
    if (ty == T_DATA) {
        if (st == ST_TRANSFER) {
            unsigned char exp = (unsigned char)(last_seq + 1u);
            if (last_type == T_DATA && sq == last_seq) {  /* a repeat: our ACK was lost */
                tx2(ACK_B, sq);
                arm_idle();
                return;
            }
            if (sq == exp) {
                if (cum + ln > h_length) { abort_c("ovr"); return; } /* too much */
                {
                    volatile unsigned char *dst =
                        (volatile unsigned char *)(h_base + cum);
                    unsigned int i;
                    for (i = 0; i < ln; i++)
                        dst[i] = pf.payload[i];
                }
                cum += ln;
                last_type = T_DATA; last_seq = sq;
                /* check again: the loop above takes a while */
                if (ovf_check()) return;
                tx2(ACK_B, sq);
                if (cum == h_length) enter_post();
                else arm_idle();
                return;
            }
            abort_c("gap");                       /* a frame is missing */
            return;
        }
        /* later, only a repeat of the last data frame gets an answer */
        if (last_type == T_DATA && sq == last_seq &&
            (st == ST_POST || st == ST_VERIFIED || st == ST_FAIL ||
             st == ST_LAUNCH_PENDING)) {
            tx2(ACK_B, sq);
            if (st != ST_POST) arm_idle();        /* no idle timeout in POST */
            return;
        }
        return;
    }

    /* ---- status question, launch command ---- */
    if (ty == T_STAT || ty == T_LAUNCH) {
        if (st == ST_TRANSFER) { abort_c("gap"); return; } /* data is missing */
        if (sq != last_seq) return;               /* about some other transfer */
        if (ty == T_STAT) {
            if (st == ST_POST)          { tx2(STAT_B, STAT_BUSY); return; }
            if (st == ST_VERIFIED)      { tx2(STAT_B, STAT_OK);  arm_idle(); return; }
            if (st == ST_FAIL)          { tx2(STAT_B, STAT_FAIL); arm_idle(); return; }
            if (st == ST_LAUNCH_PENDING){ tx2(STAT_B, STAT_OK);  arm_idle(); return; }
            return;
        }
        if (st == ST_VERIFIED) {
            tx2(ACK_B, sq);
            launch_dl = now() + T_LAUNCH_CYC;
            st = ST_LAUNCH_PENDING;
            arm_idle();
            return;
        }
        if (st == ST_LAUNCH_PENDING) {            /* a repeat: our ACK was lost */
            tx2(ACK_B, sq);
            launch_dl = now() + T_LAUNCH_CYC;
            arm_idle();
            return;
        }
        return;
    }
}

// -------------------------------------------------------------- byte pump
// Take every byte that has arrived.
static void pump(void)
{
    while (!(UART_STAT_R & STAT_RXEMPTY)) {
        unsigned char b = (unsigned char)(UART_DATA_R & 0xFFu);

        if (launch_dl) launch_dl = now() + T_LAUNCH_CYC;  /* not silent: wait again */

        if (st == ST_OVF_DEAD) continue;
        if (ovf_check()) continue;

        if (st == ST_DRAIN) {
            drain_dl = now() + DRAIN_SILENCE_CYC;
            continue;
        }

        switch (pf.ps) {
        case P_IDLE:
            if (b == FRAME_START) {
                pf.ps = P_TYPE;
                pf.tbyte_dl = now() + T_BYTE_CYC;
                if (st == ST_TRANSFER) arm_idle();
            }
            break;
        case P_TYPE:
            pf.tbyte_dl = now() + T_BYTE_CYC;
            if (b != T_HDR && b != T_DATA && b != T_STAT && b != T_LAUNCH) {
                drain_b();
                break;
            }
            pf.type = b;
            pf.ps = P_SEQ;
            break;
        case P_SEQ:
            pf.tbyte_dl = now() + T_BYTE_CYC;
            pf.seq = b;
            pf.ps = P_LEN0;
            break;
        case P_LEN0:
            pf.tbyte_dl = now() + T_BYTE_CYC;
            pf.len = b;
            pf.ps = P_LEN1;
            break;
        case P_LEN1:
            pf.tbyte_dl = now() + T_BYTE_CYC;
            pf.len |= ((unsigned int)b << 8);
            if (pf.type == T_STAT || pf.type == T_LAUNCH) {
                if (pf.len != 0u) { drain_b(); break; }
            } else {
                if (pf.len < 1u || pf.len > LEN_MAX_PAYLOAD) { drain_b(); break; }
            }
            pf.got = 0;
            pf.crc_calc = 0xFFFFFFFFu;
            pf.crc_calc = crc_step(pf.crc_calc, pf.type);
            pf.crc_calc = crc_step(pf.crc_calc, pf.seq);
            pf.crc_calc = crc_step(pf.crc_calc, (unsigned char)(pf.len & 0xFFu));
            pf.crc_calc = crc_step(pf.crc_calc, (unsigned char)(pf.len >> 8));
            pf.crc_got = 0;
            pf.crc_bytes = 0;
            pf.ps = (pf.len == 0u) ? P_CRC : P_PAYLOAD;
            break;
        case P_PAYLOAD:
            pf.tbyte_dl = now() + T_BYTE_CYC;
            pf.payload[pf.got++] = b;
            pf.crc_calc = crc_step(pf.crc_calc, b);
            if (pf.got == pf.len) pf.ps = P_CRC;
            break;
        case P_CRC:
            pf.tbyte_dl = now() + T_BYTE_CYC;
            pf.crc_got |= ((unsigned int)b << (8u * pf.crc_bytes));
            pf.crc_bytes++;
            if (pf.crc_bytes == 4u) {
                parser_reset();
                if ((pf.crc_calc ^ 0xFFFFFFFFu) == pf.crc_got) {
                    dispatch();
                } else {
                    if (!ovf_check()) tx2(NAK_B, pf.seq);
                }
            }
            break;
        default:
            parser_reset();
            break;
        }
    }
}

// -------------------------------------------------------------- POST work
// One step: check the CRC of 4 KiB of the program or, when that is done, read 4 KiB to empty
// the D-cache.
#define POST_CHUNK 4096u
#define EVICT_CHUNK_WORDS 1024u

static void post_chunk(void)
{
    if (!post_evict_done) {
        if (post_idx < h_length) {
            volatile unsigned char *src = (volatile unsigned char *)h_base;
            unsigned int end = post_idx + POST_CHUNK;
            if (end > h_length) end = h_length;
            while (post_idx < end) {
                post_crc = crc_step(post_crc, src[post_idx]);
                post_idx++;
            }
            return;
        }
        if ((post_crc ^ 0xFFFFFFFFu) != h_crc) {
            post_outcome(ST_FAIL);
            return;
        }
        if (!evict_span_step(post_span, &post_evict_idx, EVICT_CHUNK_WORDS))
            return;
        post_evict_done = 1;
        if (ovf_check()) return;
        verify_pass();
    }
}

// ------------------------------------------------------------------ timers
static void timers(void)
{
    unsigned long long t = now();

    if (st == ST_OVF_DEAD) return;

    /* a frame stopped half way */
    if (st != ST_DRAIN && pf.ps != P_IDLE && expired(t, pf.tbyte_dl)) {
        drain_b();
        return;
    }

    if (st == ST_DRAIN) {
        if (expired(t, drain_dl)) {
            st = drain_sigma;
            return;
        }
        /* the idle timeout runs on while draining */
        if (idle_dl && drain_sigma != ST_HUNTING && drain_sigma != ST_POST &&
            expired(t, idle_dl)) {
            if (drain_sigma == ST_TRANSFER ||
                drain_sigma == ST_LAUNCH_PENDING) {
                abort_c("idle");
            } else {
                cum = 0; last_type = 0; last_seq = 0;
                idle_dl = 0; launch_dl = 0;
                drain_sigma = ST_HUNTING;
            }
        }
        return;
    }

    /* 1 s of silence after the launch command: start the program */
    if (st == ST_LAUNCH_PENDING && launch_dl && expired(t, launch_dl)) {
        if (ovf_check()) return;
        /* Start cores 1 to 3, and wait until each has taken its request back: otherwise it could
         * take back the program's own first request instead. Core 0 also waits until its last byte
         * is sent. */
        __boot_entry = h_entry;
        MSIP(1) = 1u; MSIP(2) = 1u; MSIP(3) = 1u;
        while (MSIP(1) | MSIP(2) | MSIP(3))
            ;
        while (!(UART_STAT_R & STAT_TXIDLE))
            ;
        ((void (*)(void))h_entry)();
        for (;;) ;
    }

    /* nothing from the host for 2 s */
    if (idle_dl && expired(t, idle_dl)) {
        if (st == ST_TRANSFER || st == ST_LAUNCH_PENDING) {
            abort_c("idle");
            return;
        }
        if (st == ST_VERIFIED || st == ST_FAIL) {
            cum = 0; last_type = 0; last_seq = 0;
            idle_dl = 0; launch_dl = 0;
            parser_reset();
            st = ST_HUNTING;
        }
    }
}

// -------------------------------------------------------------------- main
int main(void)
{
    unsigned long long svc_dl;

    crc_init();
    uart_puts("riscv-quad uart-loader v2\n");

    /* wait until the DDR3 memory is ready */
    while (!(CALIB_STATUS & 1u)) {
        if (now() >= CALIB_TIMEOUT_CYC) {
            uart_puts("calib=TIMEOUT\n");
            for (;;) ;
        }
    }

    st = ST_HUNTING;
    parser_reset();
    cum = 0; last_type = 0; last_seq = 0;
    idle_dl = 0; launch_dl = 0;

    svc_dl = now() + T_SVC_CYC;
    for (;;) {
        if (ovf_check()) { pump(); continue; }
        pump();
        timers();
        /* POST goes on during DRAIN too. Between chunks, the UART is read again once T_SVC_CYC has passed;
         * a chunk itself is not interrupted, so a gap can be longer than that. */
        if (st == ST_POST || (st == ST_DRAIN && drain_sigma == ST_POST)) {
            post_chunk();
            if (expired(now(), svc_dl)) {
                pump();
                svc_dl = now() + T_SVC_CYC;
            }
        }
    }
}
