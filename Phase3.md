# ParaScan – Phase 3 Report

**Course:** CSE233 Operating Systems  **Group:** 40  **Name:** Adham Amr **ID:** 226102481
**Project:** Category 3 – Multi-threaded File Processor & Pipeline
**Phase 3:** CPU scheduling and dynamic memory management
---
## 1. What was added
| Part | What it does | Where (`src/`) |
|---|---|---|
| CPU scheduling | Every file is a **job**. The scheduler (FCFS or SJF) orders the jobs, prints the schedule with waiting and turnaround times, and the child processes are started in that order. | `parascan.c` – `schedule()`, `print_schedule()`, `scan()` |
| Dynamic memory | The job list, a result buffer per child, and the shared line buffer in `fcount` are allocated with `malloc` and released with `free`. | `parascan.c` – `my_malloc()`, `my_free()`, `scan()`; `fcount.c` – `main()` |
| Allocation tracking | A counter of `malloc` and `free` calls is printed after a scheduled scan, to show that nothing leaks. | `parascan.c` – `my_malloc()`, `my_free()` |
The scheduler is used by adding the option `-s fcfs` or `-s sjf`. Without `-s`, the program behaves exactly as in Phases 1 and 2.
## 2. CPU scheduling
### 2.1 Tasks and their information
Each file to scan is one job (`struct job`):
| Field | Meaning |
|---|---|
| `name` | the file |
| `arrival` | arrival time: 0, because all files are submitted together |
| `burst` | burst time = the file's size in bytes (read with `stat`) |
| `start`, `finish` | planned by the scheduler |
| `wait`, `turnaround` | `start - arrival`, `finish - arrival` |
| `pid`, `read_fd` | the child process and its pipe (execution status is the STATUS column of the report: OK or ERROR) |
The time unit of the simulation is **1 byte**: a bigger file is a longer job.
### 2.2 The algorithms
Both run the jobs one after another on one imaginary CPU (a user-space simulation; the Linux scheduler is not changed).
- **FCFS (First Come First Served):** the jobs run in the order the files were given.
- **SJF (Shortest Job First, non-preemptive):** the job with the smallest burst runs first. `schedule()` sorts the job list by burst with a stable insertion sort, then computes for each job in order: `start = max(clock, arrival)`, `finish = start + burst`, `wait = start - arrival`, `turnaround = finish - arrival`.
### 2.3 Why SJF is appropriate
The size of a file is known before it is processed, and it is a good estimate of how long `fcount` will take. SJF is the algorithm that gives the smallest **average waiting time** when the run times are known, so many small files are not stuck behind one big file. FCFS is also available for comparison. (The risk of SJF, starvation of big jobs, does not matter here: the jobs are a finite batch.)
### 2.4 How it controls the execution
After scheduling, the job array is in the scheduled order. The launch loop (`fork` + `execvp`) and the collect loop (`waitpid`) follow that array, so the children are started in the scheduled order and the report is printed in it.
## 3. Dynamic memory management
| Memory | Allocated (`malloc`) | Released (`free`) | Why |
|---|---|---|---|
| Job list (`struct job`, one per file) | start of `scan()` | end of `scan()`, after the report | holds the file names, burst times, schedule, PIDs, pipes and results; its size depends on how many files the user gives |
| Result-line buffer (200 bytes, one per child) | collect loop, before reading the pipe | end of the same loop iteration | holds the one result line that the child sends through the pipe |
| Shared buffer of 16 line slots | `main()` of `fcount`, before the threads are created | end of `main()`, after `pthread_join` | the Phase 2 producer–consumer buffer, now dynamic |
**Allocation failures are handled:**
- `my_malloc()` checks the result of `malloc`, prints "out of memory" and returns NULL. If the job list cannot be allocated, `scan()` returns without starting any child. If a result buffer cannot be allocated, the child is still reaped and its row shows an ERROR.
- In `fcount`, if the buffer cannot be allocated, the child prints a message, closes its file and exits with code 4; the parent shows "child is out of memory".
**No leaks:** every allocation has a matching `free` on every path. After a scheduled scan the program prints the counters, for example `malloc calls=3, free calls=3`.
## 4. Integration with Phases 1 and 2
| Phase | Used by Phase 3 |
|---|---|
| Phase 1 (processes) | The schedule decides the order in which `fork()` and `execvp()` start the children; `waitpid` collects them in the same order. |
| Phase 2 (pipes, threads) | Each job's result still comes through its pipe into the buffer allocated by the job loop; each child still uses worker threads, semaphores and mutexes; `-p`, `-t` and `-u` work together with `-s`. |
| Phase 3 | The job list and buffers are the data that the application works on, not a separate demo. |
## 5. Build and run
```
make
./parascan [-p pattern] [-d seconds] [-t threads] [-s fcfs|sjf] [-u] file1 file2 ...
./parascan                 # menu: options 5 and 8 now ask "Scheduling: fcfs or sjf"
```
## 6. Tests and results
Test files: `hello.txt` (91 bytes) and `story.txt` (145 bytes). PIDs differ from run to run; the schedule is always the same.

### Test 1 – FCFS (big file first)
`./parascan -s fcfs story.txt hello.txt`

```
SCHEDULE (FCFS, first come first served) - time unit = 1 byte of file size
ORDER  FILE       ARRIVAL    BURST    START   FINISH     WAIT  TURNAROUND
    1  story.txt        0      145        0      145        0         145
    2  hello.txt        0       91      145      236      145         236
Average waiting time = 72.5, average turnaround time = 190.5
```

### Test 2 – SJF (same files, same order on the command line)
`./parascan -s sjf story.txt hello.txt`

```
SCHEDULE (SJF, shortest job first) - time unit = 1 byte of file size
ORDER  FILE       ARRIVAL    BURST    START   FINISH     WAIT  TURNAROUND
    1  hello.txt        0       91        0       91        0          91
    2  story.txt        0      145       91      236       91         236
Average waiting time = 45.5, average turnaround time = 163.5
```

SJF changed the order and reduced the average waiting time from 72.5 to 45.5. The children were launched in that order (`launched child ... for hello.txt` first) and the report lists `hello.txt` first. Both give the same counts: `hello.txt` 3 / 18 / 91 and `story.txt` 5 / 28 / 145, TOTAL 8 / 46 / 236.

### Test 3 – Memory is released
The last line of every scheduled run:

```
[memory] malloc calls=3, free calls=3, bytes allocated=736
```
One job list plus one result buffer per file: 3 allocations and 3 releases for two files.

### Test 4 – No leaks and no invalid access (Valgrind)
```
valgrind --leak-check=full ./parascan -s sjf -t 3 -p the hello.txt story.txt
valgrind --leak-check=full ./fcount story.txt -t 4
```
Result of the first command :

```
[memory] malloc calls=3, free calls=3, bytes allocated=736
==5460== in use at exit: 0 bytes in 0 blocks
==5460== total heap usage: 8 allocs, 8 frees, 13,968 bytes allocated
==5460== All heap blocks were freed -- no leaks are possible
==5460== ERROR SUMMARY: 0 errors from 0 contexts (suppressed: 0 from 0)
```

Valgrind counts every allocation of the whole program (8, including the C library's own buffers); our counter counts only the job list and the result buffers (3). Both are fully freed. The second command (`fcount`) is expected to give the same "no leaks" result.

### Test 5 – Many files, scheduler in the menu
Menu option 8 ("Scan ALL the files in a folder") with scheduler `sjf` orders every file of the folder from smallest to largest. With 150 files on the command line, the job list simply grows (151 `malloc` calls and 151 `free` calls) and everything is released.

### Test 6 – Allocation failure
With `malloc` made to fail on purpose (a test shim), the job-list failure prints `parascan: out of memory` and starts nothing; the buffer failure in `fcount` gives exit code 4 and an ERROR row `child is out of memory`. No crash, no zombies.

### Test 7 – Phases 1 and 2 still work
Without `-s`, the output is the same as before (3 / 18 / 91 and 5 / 28 / 145). `-t 4` still gives exact totals and `-u` still shows the race.

## 7. Limitations

- The scheduling is a simulation of one CPU. All children still run in parallel in reality; the schedule decides the order they are started in and what the report shows.
- Burst time is the file size, which is an estimate of the work, not a measurement.
- Arrival times are all 0 (the files are submitted together).
- Only FCFS and SJF are implemented (the requirement asks for at least one).
