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

## How the process grew

It did not start like this. Most of the rules came from a mistake, and getting them right took about as long as the chip.

| When | What changed | Why |
|---|---|---|
| from the start, July | Codex writes every test; the agent that writes the chip never does | a test written by the author of the code tends to pass it |
| from the start | every step reviewed by Codex and a fresh Claude | one model misses what another catches |
| 19 July | the board may be used without asking each time, but every run names its bitstream by checksum, changes one thing and keeps every byte | so that a board result can be traced to exactly what ran |
| 21 July | hard questions settled by a debate between the two models, with cross-examination | a single review had given the wrong answer; the debate overturned it |
| 22 July | the whole suite before a step is called done | a change broke a test that only the whole suite ran |
| 2 September | the Codex model named on every call, and checked in its output | for weeks the records had named the wrong model: the tool had used whatever its default was |
| October | the whole suite every night on the build machine; the hosted runs on GitHub only twice a month | the hosted runs kept hitting their spending limit |
| 13 October | an outside review by three models, then a plan of 13 fixes that Eli decided | see below |
| 23 to 30 November | at most three review rounds, with a written ledger of every finding and its evidence; at the cap, Eli decides | before, a change went in anyway after five rounds |
| 3 and 4 December | Eli signs every change to the chip, and no agent can sign in Eli's place; a test change that loosens a check needs Eli's decision; the reviewers' original reports are kept with each change | both agents ran as the same user on one machine, so nothing but these rules stopped an agent from changing a test or a record |
| 3 December | two boards, each named by its serial number, and used only through a tool that books it | two projects shared the machine and its boards |

Most of this is what a chip team does anyway: verification kept apart from design, two reviewers, the whole regression before a
merge, a nightly run, sign-off by an owner, control over changes to the tests, and lab equipment booked by serial number. Here
the engineers were models, so each rule had to be written down, and each was tried out on the next change.

## The models

Models changed during the project, and the records say which did what.

- **Codex:** gpt-5.5 and gpt-5.6-sol in July. A count of all its session logs on 2 September showed gpt-5.6-sol from 21 July on;
  the records had said gpt-5.5, because nobody had fixed the model and the tool used its default. From September gpt-6-astra.
  In October, astra for the chip and for hard reasoning, gpt-6.1-sol for the tests and the rest. From 20 November, gpt-6.2-astra
  for every call about the hardware, tests included; from 12 December, gpt-6.3-astra.
- **Claude, writing:** the model of each session is not always recorded. The records name Opus 4.8 and Fable 5.1 in September.
  This copy was made with Opus 5.5.
- **Claude, reviewing:** a fresh Fable 5.1 by default. From 23 September, Opus 5.5 when Eli chose it, the first time because
  Fable's usage limit had been reached. From 25 November, Fable 5.2: Eli asked for "the newest."
- **The outside review, 13 October:** Claude Fable 5.1, Claude Opus 5.5 and gpt-6-astra, each reading the whole project on its own.
- **The audit and this copy, 11 December:** Claude Opus 5.5 and gpt-6.2-astra. Eli held back publishing until the newest models
  had read it.
- **The re-made copy, 17 and 18 December:** written by Claude Opus 5.5, its tests by gpt-6.3-astra, read by Claude Fable 5.2
  and gpt-6.3-astra.

## When

| | |
|---|---|
| 16 July 2026 | the start, from a design written beforehand |
| 17 July | the first program prints on the board, on one core |
| 13 August | four cores read the digits on the board |
| 27 September | the Zba and Zbb instructions |
| 13 to 14 October | an outside review, below; every atomic instruction runs on the board |
| 11 December | interrupts, the reset fix, NuttX on four cores; an audit, below; this copy, and its first board session |
| 17 December | this copy re-made from the reviewed design, and NuttX from the reviewed port; its second board session |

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

This repository is new: built from the original by a script, without its history or its notes. On 11 December, Codex
attacked the plan first. Codex wrote all the new tests, in eleven runs. Codex and a fresh Claude each read the result as a
hostile stranger would, and what they found was fixed. The full suite ran in a container that has nothing but Ubuntu's
packages and no network. Then the chip ran on the board once, for [recordings](recordings/2026-12-11/).

On 17 December the chip, the boot loader and the NuttX port were made again from the reviewed version of the original,
changing only comments and the few parts listed beside the script that checks this (outside this repository). Codex wrote
the tests for it in three runs. The full suite and NuttX's tests ran on the machine they were built on, the chip was built
for the board, and it ran on the board a second time, for [recordings](recordings/2026-12-17/). Codex and a fresh Claude read
it as strangers again; the serious points they found were fixed or are in [known-problems.md](known-problems.md), and some
small ones were left.

That leaves 273 quick tests, 1,200 in all, 40 for NuttX, 45 deliberate bugs, and two sessions on one board.
