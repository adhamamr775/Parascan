# ParaScan – Phase 3 Report

**Course:** CSE233 Operating Systems  **Group:** 40  **Name:** Adham Amr **ID:** 226102481
**Project:** Category 3 – Multi-threaded File Processor & Pipeline
**Phase 3:** CPU scheduling simulation (FCFS / SJF) and dynamic memory management

---

## 1. Overview

Phases 1 and 2 already run every file as its own process (`fork`/`execvp`), talk to each child over a
pipe, and count lines/words/characters/matches with worker threads inside `fcount`. Phase 3 adds two
things on top of that, without changing how the real processes run:

1. **CPU scheduling** — every file becomes a *job* with a burst time (its size in bytes). `-s fcfs` or
   `-s sjf` simulates how those jobs would be ordered on one hypothetical CPU, and prints the resulting
   start/finish/waiting/turnaround times.
2. **Dynamic memory management** — every `malloc` in `parascan.c` goes through a small counted
   allocator, so the program can report, at the end of a run, exactly how many blocks were allocated
   and how many were freed.

Both are bookkeeping layered on top of Phase 1/2's real parallelism — neither one changes the fact that
every child still runs concurrently.

## 2. Requirements and where they are met

| Requirement | How it is met | Where (`src/parascan.c`) |
|---|---|---|
| A CPU scheduling algorithm | `schedule()` orders the job list (FCFS: as given; SJF: ascending burst, stable insertion sort) | `schedule()` |
| Scheduling metrics | Start, finish, waiting and turnaround time per job, plus the averages | `print_schedule()` |
| Dynamic memory allocation | Every allocation goes through a wrapper around `malloc`/`free` | `my_malloc()`, `my_free()` |
| Proof that memory is managed correctly | A `[memory]` line reports `malloc_calls` vs `free_calls` and total bytes | end of `scan()` |

## 3. Design

### 3.1 The job model: one file = one job
Each file becomes a `struct job`: a name, an **arrival** time (always 0 — every file is "submitted" at
the same moment), and a **burst** time, read from `stat()` as the file's size in bytes — a simple,
deterministic stand-in for "how long the job would take to run".

### 3.2 `schedule()` — FCFS and SJF on one simulated CPU
For `sjf`, an insertion sort reorders the jobs by ascending burst time. It only moves a job earlier when
the one before it has a *strictly* larger burst, so two jobs with equal burst times keep their original
order (a stable sort). For `fcfs` the jobs are left exactly as given.

A simulated `clock` then tracks when one imaginary CPU is next free. Each job in turn gets:
- `start` = the later of the clock or its own arrival
- `finish` = `start + burst`
- `wait` = `start - arrival`
- `turnaround` = `finish - arrival`

### 3.3 `print_schedule()` — the printed timetable
Formats the table above and prints the **average waiting time** and **average turnaround time** across
all jobs — the two numbers Test 1 below uses to compare FCFS and SJF directly.

### 3.4 Important: the simulation never changes real scheduling
`-s` only changes two things: the order jobs are listed in, and the numbers printed by
`print_schedule()`. It does **not** change how the real child processes are run — Loop 1 (fork + exec)
still launches every child without waiting, so all of them run concurrently no matter which schedule
was chosen. Test 3 below proves this with `ps --forest`.

### 3.5 Dynamic memory: `my_malloc()` / `my_free()`
`my_malloc()` wraps `malloc()`, checks for failure, and increments `malloc_calls` and
`bytes_allocated`; `my_free()` wraps `free()` and increments `free_calls` (ignoring a `NULL` pointer,
same as `free()` itself does). Every allocation in `parascan.c` — the job list and each child's
result-line buffer — goes through these wrappers, so the counters at the end of a run are a complete,
honest account of what was allocated and what was released.

## 4. Build and run

```
make                                        # builds parascan and fcount
./parascan -s fcfs file1 file2 ...          # First-Come-First-Served schedule
./parascan -s sjf  file1 file2 ...          # Shortest-Job-First schedule
```

`-s` is optional and can be combined with `-p`, `-d`, `-t` and `-u` from Phases 1–2. Without `-s`, no
schedule is simulated and no `[memory]` line is printed.

## 5. Tests and results

Test files: `hello.txt` (91 bytes, 3 lines) and `story.txt` (145 bytes, 5 lines, one blank).

### Test 1 – FCFS vs SJF order the same two jobs differently
Command: `./parascan -s fcfs story.txt hello.txt`, then `./parascan -s sjf story.txt hello.txt`
(story.txt listed first on the command line in both cases).

```
SCHEDULE (FCFS, first come first served) - time unit = 1 byte of file size
ORDER  FILE       ARRIVAL    BURST    START   FINISH     WAIT  TURNAROUND
    1  story.txt        0      145        0      145        0         145
    2  hello.txt        0       91      145      236      145         236
Average waiting time = 72.5, average turnaround time = 190.5
```

```
SCHEDULE (SJF, shortest job first) - time unit = 1 byte of file size
ORDER  FILE       ARRIVAL    BURST    START   FINISH     WAIT  TURNAROUND
    1  hello.txt        0       91        0       91        0          91
    2  story.txt        0      145       91      236       91         236
Average waiting time = 45.5, average turnaround time = 163.5
```

- FCFS keeps the command-line order (story.txt, then hello.txt): average waiting time **72.5**.
- SJF moves the smaller file (hello.txt, 91 bytes) ahead of the larger one even though it was listed
  second: average waiting time drops to **45.5** — exactly the result SJF is supposed to give, since
  running the shortest job first minimizes the average time jobs spend waiting.

![Schedule: FCFS vs SJF](screenshots/08_schedule_fcfs_vs_sjf.png)

### Test 2 – the counted results don't depend on the schedule
Both commands above still print the same scan report regardless of `-s`:

```
FILE          LINES     WORDS     CHARS   MATCHES  STATUS
hello.txt         3        18        91         -  OK
story.txt         5        28       145         -  OK
TOTAL             8        46       236         -
```

Confirms the scheduler is pure bookkeeping — it reorders the printed timetable and the launch order,
never the actual counts.

### Test 3 – the real processes still run in parallel, whatever the simulated schedule says
Command:
```
./parascan -s fcfs -d 2 story.txt hello.txt & sleep 1; ps -o pid,ppid,stat,cmd --forest -C parascan -C fcount; wait
```

```
  PID  PPID STAT CMD
  516   515 S    ./parascan -s fcfs -d 2 story.txt hello.txt
  518   516 S     \_ fcount story.txt -d 2
  519   516 S     \_ fcount hello.txt -d 2
```

Even though the FCFS schedule above says story.txt should occupy the CPU from time 0–145 before
hello.txt even starts, `ps --forest` taken one second into the real run shows **both** `fcount` children
already alive with the same parent PID (516) — proof that Loop 1 never waits for one job to "finish" on
the simulated clock before starting the next one for real.

![Process tree while scheduled](screenshots/09_schedule_ps_tree.png)

### Test 4 – the memory report proves nothing leaked
Command: `./parascan -s sjf -p the hello.txt story.txt`

```
[memory] malloc calls=3, free calls=3, bytes allocated=736
```

Three allocations this run: the two-job list, plus one result-line buffer per child (2 files). All three
were freed, so `malloc_calls == free_calls`, with `bytes_allocated` accounting for every byte
`my_malloc()` ever handed out.

![Memory report](screenshots/10_memory_report.png)

## 6. Explanation of each screenshot

| Screenshot | What it shows | What to look at | Requirement it proves |
|---|---|---|---|
| `08_schedule_fcfs_vs_sjf.png` | The FCFS and SJF schedules for the same two files, story.txt listed first. | SJF reorders hello.txt ahead of story.txt; its average waiting time (45.5) is lower than FCFS's (72.5). | **Scheduling algorithm** and its waiting-time metric. |
| `09_schedule_ps_tree.png` | `ps --forest` taken mid-run, with `-d 2` slowing the children down enough to observe them. | Both `fcount` children alive at once under the same parent PID, despite FCFS's simulated order. | The scheduler is a **simulation** — it doesn't serialize the real, already-parallel processes. |
| `10_memory_report.png` | The `[memory]` line at the end of a scheduled run. | `malloc calls` equals `free calls`. | **Dynamic memory management** with no leaks. |

## 7. Limitations

- The scheduler simulates one hypothetical CPU; it never changes how the real OS actually runs the
  already-parallel `fcount` processes (Test 3).
- Burst time is approximated as a file's size in bytes, not an actual measured run time — a standard
  simplification for teaching FCFS/SJF, but a simplification nonetheless.
- Every job's arrival time is 0, so this demonstrates non-preemptive scheduling with simultaneous
  arrivals only — it doesn't show staggered arrivals or preemption.
- The `[memory]` line is only printed when `-s` is used, since it was added to prove the Phase 3 memory
  claim alongside the scheduling output, not because the two features depend on each other.

## 8. Files

```
src/parascan.c   scheduler (schedule, print_schedule), counted allocator (my_malloc/my_free), scan()
Makefile         make / make clean
hello.txt  story.txt   sample inputs
Phase3.md        this document
screenshots/     08_schedule_fcfs_vs_sjf.png ... 10_memory_report.png
```
