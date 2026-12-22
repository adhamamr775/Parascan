# ParaScan – Phase 2 Report

**Course:** CSE233 Operating Systems  **Group:** 40  **Name:** Adham Amr **ID:** 226102481
**Project:** Category 3 – Multi-threaded File Processor & Pipeline
**Phase 2:** Pipes (IPC), Pthreads worker threads, mutexes and semaphores, safe concurrent processing

---

## 1. Overview

ParaScan counts lines, words, characters and pattern matches in one or more text files.

- **Phase 1:** the parent `parascan` creates one child process per file (`fork` + `execvp`). The children run in parallel and the parent reaps each one with `waitpid`.
- **Phase 2 (this phase):** each child (`fcount`) now uses several worker threads. Results travel back to the parent through a pipe, and shared data is protected with semaphores and mutexes.

```
parascan (parent)
   ├─ fork+exec ─▶ fcount file1 ─┐   reader thread ─▶ [shared buffer] ─▶ N worker threads
   ├─ fork+exec ─▶ fcount file2 ─┤                                            │
   │                             │                                  shared totals (mutex)
   └─◀──────── pipe: one result line per child ◀───────────────────────────────┘
```

## 2. Requirements and where they are met

| Requirement | How it is met | Where (`src/`) |
|---|---|---|
| Pipes / IPC | One pipe per child. Child's stdout is redirected into it with `dup2`; parent reads one result line per child. | `parascan.c` – `scan()` |
| Multiple Pthreads worker threads | `-t N` workers created with `pthread_create`, waited for with `pthread_join` (N clamped to 1–16). | `fcount.c` – `main()`, `worker()` |
| Shared buffer | Bounded producer–consumer buffer of 16 slots; the main thread reads lines (producer), workers count them (consumers). | `fcount.c` – `put()`, `get()` |
| Semaphores | `empty_slots` (starts at 16) and `full_slots` (starts at 0) stop the buffer overflowing or running empty. | `fcount.c` – `put()`, `get()` |
| Mutexes | `buf_lock` protects the buffer positions; `result_lock` protects the shared totals. | `fcount.c` – `put()`, `get()`, `worker()` |
| Safe concurrent processing | Totals are exact with the locks; the `-u` option turns off `result_lock` to demonstrate a race condition. | `fcount.c` – `worker()` |

## 3. Design

### 3.1 Processes and pipes (`parascan.c`)
1. `pipe(fd)` is created before `fork()`.
2. The child closes unused ends, calls `dup2(fd[1], STDOUT_FILENO)`, then `execvp("./fcount", args)`.
3. The parent closes the write end, so end-of-file is seen when the child exits.
4. Loop 1 launches every child without waiting. Loop 2 reads each result line, calls `waitpid` and reports the exit status. No zombie processes remain.
5. Only the single result line goes through the pipe (stdout); log messages go to stderr.

### 3.2 Threads and shared buffer (`fcount.c`)
- The **main thread** is the reader: it reads the file line by line and calls `put()`.
- Each **worker** loops: `get()` a line, stop on the end marker, count characters, words and pattern matches, then add them to the shared totals.
- After the last line the reader puts one end marker per worker, so every worker exits cleanly.
- `pthread_join` waits for all workers before the result line is printed.

### 3.3 Synchronisation

| Object | Type | Protects / purpose |
|---|---|---|
| `empty_slots` | semaphore | reader waits when the buffer is full |
| `full_slots` | semaphore | workers wait when the buffer is empty |
| `buf_lock` | mutex | `in_pos`, `out_pos` and the slots (no two workers take the same line) |
| `result_lock` | mutex | `total_lines/words/chars/matches` (no lost updates) |

Each worker copies its line into a local variable and counts it without holding a lock; a lock is held only for the short update of the totals.

### 3.4 Pattern search (`-p`)
Each worker uses `strstr` to count non-overlapping, case-sensitive occurrences of the pattern. Without `-p`, the MATCHES column shows `-`.

### 3.5 Exit codes of `fcount`
0 = success, 1 = file could not be opened, 2 = bad usage, 3 = thread creation failed. If `exec` fails the child exits with 127. The parent shows these as OK or ERROR rows.

### 3.6 Menu mode
Running `./parascan` with no arguments opens a menu: 1 create a file, 2 add lines, 3 replace a line, 4 view a file, 5 scan the listed files, 6 open a file in an editor, 7 list the files in a folder, 8 scan all files in a folder, 0 exit.

## 4. Build and run

```
make                       # builds parascan and fcount
./parascan [-p pattern] [-d seconds] [-t threads] [-u] file1 file2 ...
./parascan                 # interactive menu
```

| Option | Meaning |
|---|---|
| `-p pattern` | count occurrences of the pattern |
| `-t threads` | worker threads per file (default 1, maximum 16) |
| `-d seconds` | child sleeps first (used to observe processes with `ps`) |
| `-u` | unsafe mode: no `result_lock` (race-condition demo) |

## 5. Tests and results

Test files: `hello.txt` (3 lines), `story.txt` (5 lines) and a large file `big.dat` made by repeating them (2,097,152 lines; `wc` gives 2,097,152 lines / 12,058,624 words / 61,865,984 chars).

### Test 1 – Normal run with pattern
`./parascan -p the hello.txt story.txt`

| FILE | LINES | WORDS | CHARS | MATCHES | STATUS |
|---|---|---|---|---|---|
| hello.txt | 3 | 18 | 91 | 0 | OK |
| story.txt | 5 | 28 | 145 | 3 | OK |
| TOTAL | 8 | 46 | 236 | 3 | |

Both children were launched before either was reaped and both exited with status 0.

### Test 2 – Error handling
`./parascan hello.txt nofile.txt` gives an ERROR row for `nofile.txt` (child exit code 1); `hello.txt` is still counted.

### Test 3 – Worker threads, safe mode
`./parascan -t 4 -p the big.dat` gives exact totals, 786,432 matches. The workers counted 547,407 / 503,160 / 485,325 / 561,260 lines, which add up to 2,097,152.

### Test 4 – Race condition (mutex off)
`./parascan -u -t 4 big.dat` was run three times:

| Run | Lines reported | Lines lost |
|---|---|---|
| 1 | 2,097,045 | 107 |
| 2 | 2,097,078 | 74 |
| 3 | 2,097,086 | 66 |

The totals are wrong and differ on every run. The per-worker counts in these runs still added up to 2,097,152, so the loss happens only in the shared totals. This shows that `result_lock` is necessary.

### Test 5 – Threads exist (OS view)
```
./parascan -t 4 big.dat > /dev/null 2>&1 & sleep 0.5; ps -L -o pid,lwp,nlwp,cmd -C fcount; wait
```
`parascan` has one thread (NLWP 1). Each `fcount` has the reader plus four workers (NLWP 5): five rows with the same PID and different LWP numbers.

### Test 6 – Edge cases
`-t 0` is clamped to 1 and `-t 100` to 16; an empty file gives 0 0 0 and does not hang; invalid menu input prints "Invalid option".

### Test 7 – No zombies
After every run all children were reaped by `waitpid`; `ps` showed no process in state `Z`.

## 6. Limitations

- Lines longer than 4,095 characters are split into pieces (a match across the split would be missed).
- The pattern is plain text (not a regular expression) and case-sensitive.
- A larger thread count is not automatically faster: the work per line is small and the locking has a cost. Performance comparison is left for Phase 4.

## 7. Files

```
src/parascan.c   parent process, pipes, report, menu
src/fcount.c     child process, threads, buffer, semaphores, mutexes
Makefile         make / make clean
hello.txt  story.txt   sample inputs
README.md  Phase2.md   documentation
```
