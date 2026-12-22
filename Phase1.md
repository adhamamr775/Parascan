# ParaScan – Phase 1 Report

**Course:** CSE233 Operating Systems  **Group:** 40  **Student:** Adham Amr
**Project:** Category 3 – Multi-threaded File Processor & Pipeline
**Phase 1:** Process creation, execution, identification and management (Linux system calls in C)

---

## 1. Functionality

ParaScan counts the lines, words, characters and (optionally) pattern matches of several text files **at the same time**. The parent program `parascan` starts one child process per file. Each child runs the program `fcount` on its file. The parent collects the results and prints one report with a TOTAL row.

## 2. Processes and their roles

| Process | Program | Role |
|---|---|---|
| Parent | `parascan` | Creates the children, waits for each one, reads its result, prints the report |
| Child (one per file) | becomes `fcount` after `execvp` | Opens one file, counts lines / words / chars / matches, prints one result line, exits |

Example: for `./parascan hello.txt story.txt` there are three processes: one parent and two children running in parallel.

## 3. System calls used and why

| Requirement | System call | Where (`src/parascan.c`, `scan()`) | Purpose |
|---|---|---|---|
| A. Process creation | `fork()` | launch loop | one child per file; returns 0 in the child, the child's PID in the parent, -1 on error |
| B. Process execution | `execvp("./fcount", args)` | in the child, right after `fork` | the child replaces itself with `fcount` (same PID, new program). If exec fails, the child prints an error and exits with code 127 |
| C. Identification | `getpid()`, `getppid()` | parent and child log lines | prints each process's own PID and its parent's PID, showing the parent–child relationship |
| D. Synchronisation | `waitpid(pid, &status, 0)` | collect loop | waits for each child, so no zombie remains |
| D. Exit status | `WIFEXITED`, `WEXITSTATUS`, `WIFSIGNALED`, `WTERMSIG` | after `waitpid` | tells a normal exit (code) from death by a signal; the code is shown as an OK or ERROR row |

Also used: `_exit(127)` to end a child whose `exec` failed.

## 4. Workflow

1. The parent prints its own PID (`getpid`).
2. **Launch loop:** for every file: `fork`. The child prints its PID and PPID, then calls `execvp` and becomes `fcount`. The parent records the child's PID and continues without waiting, so all children run in parallel.
3. **Collect loop:** for every child, in file order: read its result line, call `waitpid`, and print `reaped child PID=... status=exit N`.
4. The parent prints the report. A child that failed (for example, a missing file, exit code 1) appears as an ERROR row, and the other files are still reported.

Exit codes of `fcount`: 0 success, 1 file could not be opened, 2 bad usage. The child exits with 127 if `execvp` fails.

## 5. Build and run (Linux)

```
make                                     # builds parascan and fcount
./parascan [-p pattern] file1 file2 ...
./parascan                               # interactive menu (create / edit / view / scan files)
make clean                               # removes the programs
```

`-p pattern` counts occurrences of a text; without it, the MATCHES column shows `-`.
`-d seconds` makes each child sleep first, so the processes can be observed with `ps`.

## 6. Execution evidence (commands and results)

### Test 1 – Build
Commands: `make clean`, `make`, `ls`

Both programs compile with `gcc -Wall -Wextra` and no warnings.

![Build](screenshots/01_build.png)

### Test 2 – Input files
Commands: `cat hello.txt`, `cat story.txt`

`hello.txt` has 3 lines and `story.txt` has 5 lines (one is blank).

![Input files](screenshots/02_files.png)

### Test 3 – Process creation, identification, execution and termination
Command: `./parascan hello.txt story.txt`

```
[parent] PID=29573
[parent] launched child PID=29574 for hello.txt
[parent] launched child PID=29575 for story.txt
[child] PID=29574 PPID=29573 file=hello.txt
[child] PID=29575 PPID=29573 file=story.txt
[parent] reaped child PID=29574 status=exit 0
[parent] reaped child PID=29575 status=exit 0

FILE          LINES     WORDS     CHARS   MATCHES  STATUS
hello.txt         3        18        91         -  OK
story.txt         5        28       145         -  OK
TOTAL             8        46       236         -
```

- **Creation:** the parent (29573) created two children (29574, 29575) with `fork`.
- **Identification:** each child's PPID is 29573, the PID of the parent.
- **Parallelism:** both children were launched before either one was reaped.
- **Termination:** each child was reaped with `waitpid` and exited with status 0.

![Normal run](screenshots/03_run.png)

### Test 4 – Pattern search
Command: `./parascan -p the hello.txt story.txt`

| FILE | LINES | WORDS | CHARS | MATCHES | STATUS |
|---|---|---|---|---|---|
| hello.txt | 3 | 18 | 91 | 0 | OK |
| story.txt | 5 | 28 | 145 | 3 | OK |
| TOTAL | 8 | 46 | 236 | 3 | |

Parent PID 29768, children 29769 and 29770 (PPID 29768), both reaped with `exit 0`.

![Pattern search](screenshots/04_pattern.png)

### Test 5 – Error handling and exit status
Command: `./parascan hello.txt nofile.txt`

```
[child] PID=29907 PPID=29905 file=nofile.txt
nofile.txt: No such file or directory
[parent] reaped child PID=29907 status=exit 1 (file could not be opened)

FILE          LINES     WORDS     CHARS   MATCHES  STATUS
hello.txt         3        18        91         -  OK
nofile.txt        -         -         -         -  ERROR: file could not be opened
TOTAL             3        18        91         -
```

The child that could not open its file exited with code 1. The parent read that exit status through `waitpid`, showed an ERROR row for it, and still counted `hello.txt`.

![Error handling](screenshots/05_error.png)

### Test 6 – `exec` and the parent–child relationship (OS view)
Command:
```
./parascan -d 3 hello.txt story.txt & sleep 1; ps -o pid,ppid,stat,cmd --forest -C parascan -C fcount; wait
```

```
    PID    PPID STAT CMD
  30046    6498 S    ./parascan -d 3 hello.txt story.txt
  30048   30046 S     \_ fcount hello.txt -d 3
  30049   30046 S     \_ fcount story.txt -d 3
```

- The children (30048, 30049) have PPID 30046, the PID of `parascan`: they are its children.
- Their command is `fcount`, not `parascan`. They were created by `fork` as copies of `parascan` and then replaced by `fcount` with `execvp`. The PIDs are the same as the ones the parent printed when it launched them.

![Process tree](screenshots/06_ps_tree.png)

### Test 7 – No zombie processes
Command:
```
./parascan -d 3 hello.txt story.txt & sleep 5; ps -o pid,stat,cmd -C fcount; wait
```
After the children finished, `ps` printed only the header line `PID STAT CMD`: no `fcount` process is left and none is in state `Z` (zombie). Every child was reaped by `waitpid`.

![No zombies](screenshots/07_no_zombie.png)

## 7. Explanation of each screenshot

| Screenshot | What it shows | What to look at | Requirement it proves |
|---|---|---|---|
| `01_build.png` | `make clean` removes the old programs, `make` compiles `parascan` and `fcount` with `gcc -Wall -Wextra`, and `ls` lists the files. | No warnings or errors; `parascan` and `fcount` appear in the listing. | The program builds and runs on Linux. |
| `02_files.png` | The content of the two input files. | `hello.txt` has 3 lines, `story.txt` has 5 (including one blank line). | Lets the reader check the counts in the later results. |
| `03_run.png` | A normal run on two files. The parent prints its PID, launches two children, each child prints its PID and PPID, the parent reaps both, then prints the report. | Parent PID 29573; children 29574 and 29575 with PPID 29573; `reaped ... status=exit 0` twice; the table 3/18/91, 5/28/145, TOTAL 8/46/236. | **Creation** (`fork`), **identification** (`getpid`, `getppid`), **termination** (`waitpid`, exit status). |
| `04_pattern.png` | The same run with `-p the`. | MATCHES is 0 for `hello.txt` and 3 for `story.txt`, TOTAL 3. | The program passes an option on to the child process through `execvp`, and the child uses it. |
| `05_error.png` | A run where one file does not exist. | The child for `nofile.txt` prints "No such file or directory" and the parent shows `status=exit 1 (file could not be opened)`, an ERROR row, and still counts `hello.txt`. | **Exit status handling** (`WIFEXITED`, `WEXITSTATUS`): one failed child does not stop the others. |
| `06_ps_tree.png` | A run with `-d 3` (children sleep 3 s), and `ps --forest` while they are alive. | `parascan` (30046) with two children, 30048 and 30049, whose PPID is 30046; the children's command is `fcount`, not `parascan`. | **Execution** (`execvp`: same PID, new program) and the **parent–child relationship** seen from the operating system. |
| `07_no_zombie.png` | The same run, with `ps` checked after the children finished. | `ps` prints only the header `PID STAT CMD`: no `fcount` process and no state `Z`. | **Synchronisation:** every child was reaped by `waitpid`, so no zombie processes remain. |

## 8. Files

```
src/parascan.c   parent: fork, execvp, waitpid, report, menu
src/fcount.c     child program started by execvp
Makefile         make / make clean
hello.txt  story.txt   sample inputs
README.md  Phase1.md   documentation
screenshots/     01_build.png ... 07_no_zombie.png
```
