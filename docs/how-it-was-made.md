# How it was made

AI agents wrote the chip, its tests and these documents, between July and December 2026: Anthropic's Claude and OpenAI's
Codex, with one person, Eli, directing them. It took more than asking for a four-core processor with no mistakes. Most of the
work went into checking, and the checking had to be checked too.

## Who did what

- **Claude** wrote the chip (`rtl/`), the programs that run on it (`fw/`), the simulator, the build scripts and the documents.
- **Codex** wrote the C++ model of the chip (`model/`) and every test (`tb/`). It never wrote the chip. The rule was strict:
  the agent that writes the chip does not write or change a test. If a test looked wrong, it went back to Codex, or to Eli.
- **A second Claude**, started fresh with no memory of the work, reviewed each change next to Codex.
- **Eli** decided what to build and when a step was done, settled what the agents could not, allowed the runs on the board,
  and from December signed every change to the chip before it was merged.

## How a change got in

1. **The model is the judge.** `model/` does what the RISC-V manual says, one instruction at a time. A test runs the same
   program on the chip and on the model, and stops at the first difference: in any instruction a core completes, in any
   operation of the shared cache, or in memory at the end. The chip was wrong until it agreed. A few values that depend on
   timing are taken from the chip, within limits; [testing.md](testing.md) says which.
2. **Two reviewers, apart.** Codex and the fresh Claude each reviewed the change, and neither saw the other's findings until
   both had reported. A finding needed evidence: a failing test, a line of the design that the change broke, or a case that no
   test covered. A serious finding stopped the change until both reviewers agreed it was fixed, or Eli decided. By the end, a
   change without two approvals after three rounds went to Eli.
3. **All the tests, every time.** A change was merged only after the whole suite had passed on it. That rule came from a
   mistake, below.
4. **Do the tests notice?** Bugs were put into copies of the chip on purpose, to see whether a test failed.
   `make check-tests` does this here with 45 of them.
5. **How far a claim got.** Each result says where it was shown: exactly in simulation, in size, in timing, on the board, or
   in an ASIC flow. The original also took the chip through an open-source ASIC flow (OpenROAD, with the ASAP7 teaching
   process), at a level that says nothing about real silicon. That work is not in this copy.
6. **The board.** Each run named its bitstream by checksum, changed one thing, and kept every byte the board sent.

## When

| | |
|---|---|
| 16 July 2026 | the start, from a design written beforehand |
| 17 July | the first program prints on the board, on one core |
| 13 August | four cores read the digits on the board |
| 27 September | the Zba and Zbb instructions |
| 13 to 14 October | an outside review, below; every atomic instruction runs on the board |
| 11 December | interrupts, the reset fix, NuttX on four cores; an audit, below; this copy, and its one board session |

The original has 602 commits over those five months.

## What the checking caught

- **July.** A change to the model broke a test that nobody ran, because only the tests near the change were run. It was found
  at the next step, when the whole suite ran. From then on, the whole suite ran before every merge.
- **August.** Getting the tests of the four-core chip right took eight rounds of review. The nine defects found were all in
  the tests, none in the chip or its programs.
- **October.** Eli had three reviewers read the whole project, Codex and two Claude models. They found that:
  - nothing on the board ran an atomic instruction, although the project's own summary said so. The claim was withdrawn until
    a board run on 14 October ran all eleven;
  - four checks of the atomic instructions could never fail: they compared a register with itself;
  - with those fixed, a deliberately broken cache, where a store no longer cancels another core's reservation, still passed
    the whole suite. The tests were changed until it failed them;
  - another deliberate break, in how the cache handles a store that misses, passed every test there was. Two new test programs
    catch it;
  - "bit for bit" said more than was true, since a few counters were taken from the chip, not predicted. The wording was
    changed. And Claude had misquoted one finding when passing it on; Codex noticed.

## What it still got wrong

On 11 December, before this copy was made, Claude and Codex read the project as a stranger would, each checking the other.
The short version: the chip was real and it worked; the problem was how it was presented.

- **The digits were picked.** The demo showed 16 out of 16 right. The 16 had been picked from the ones the network gets right;
  on the whole test set it gets 96%. The README says so now. The 16 are still the same.
- **A board recording had been trimmed before it was checked.** That hid crash text after a reset. Its cause was a real bug:
  after a reset, cores 1 to 3 could start from an address left in memory. It is fixed (they now wait for an interrupt). The new
  recordings are whole, and the old ones are published as they were, crash text included.
- **A proof that could not see a jam.** It said the rings between the cores never jam, but it ran for 5 clock cycles and its
  alarm needed 64. The claim is withdrawn; [testing.md](testing.md) says what is known.

## This copy

This repository is new: built from the original by a script, without its history or its notes. Codex attacked
the plan first. Codex wrote all the new tests, in eleven runs. Codex and a fresh Claude each read the result as a hostile
stranger would, and what they found was fixed. The full suite ran in a container that has nothing but Ubuntu's packages and no
network. Then the chip ran on the board once, for [recordings](recordings/).

That leaves 272 quick tests, 1,198 in all, 39 for NuttX, 45 deliberate bugs, and one session on one board.
