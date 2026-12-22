/*
 * parascan - the parent. It is the only program that calls fork().
 *
 * Usage: parascan [-p pattern] [-d seconds] [-t threads] [-s fcfs|sjf] [-u] file1 file2 ...
 *
 * Phase 2: every child (fcount) counts its file with several worker threads;
 * -t sets how many, and -u turns the mutex off to demonstrate a race.
 *
 * Phase 3: -s picks a CPU scheduling algorithm. Every file is a JOB with a
 * burst time (its size in bytes). The scheduler puts the jobs in order
 * (FCFS = as given, SJF = smallest first), prints the schedule with the
 * waiting and turnaround times, and the children are started in that order.
 * The job list and the result buffers live in malloc'd memory that is freed
 * at the end; a small counter shows that every malloc has a free.
 *
 * LOOP 1 starts one child per job, without waiting, so they run together.
 *        Each child becomes ./fcount, and its stdout is a pipe to us.
 * LOOP 2 reads each result, waits for that child (waitpid), and checks
 *        how it ended.
 * Then the report is printed in the order of the jobs.
 *
 * With no arguments it opens a small menu: type, edit and view text files,
 * then scan them.
 *
 * Run it from the project folder: the child executes "./fcount".
 */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define MAX_FILES 100                        /* limit of the menu lists */
#define NAME_LEN 300                         /* longest file path we keep */
#define LINE_BYTES 200                       /* buffer for a child's result line */

struct result {
    long lines, words, chars, matches;
    int ok;                                  /* 1 if the child succeeded */
    char note[64];                           /* text for the STATUS column */
};

/* Phase 3: one job = one file to scan. The job list is allocated with malloc. */
struct job {
    char *name;                              /* the file */
    long arrival;                            /* arrival time (0 = submitted at the start) */
    long burst;                              /* burst time = size of the file in bytes */
    long start, finish;                      /* planned by the scheduler */
    long wait, turnaround;                   /* start - arrival, finish - arrival */
    pid_t pid;                               /* child process of this job */
    int read_fd;                             /* read end of this job's pipe */
    struct result res;
};

static void usage(void)
{
    fprintf(stderr,
            "usage: parascan [-p pattern] [-d seconds] [-t threads] [-s fcfs|sjf] [-u] file1 file2 ...\n");
}

/* ---------------- Phase 3: dynamic memory ---------------- */

static int malloc_calls = 0;                 /* how many blocks were allocated */
static int free_calls = 0;                   /* how many were released */
static long bytes_allocated = 0;

/* malloc with a check and a counter. Returns NULL when memory is short. */
static void *my_malloc(size_t size)
{
    void *p = malloc(size);
    if (p == NULL) {
        fprintf(stderr, "parascan: out of memory (%zu bytes)\n", size);
        return NULL;
    }
    malloc_calls++;
    bytes_allocated += (long)size;
    return p;
}

static void my_free(void *p)
{
    if (p != NULL) {
        free(p);
        free_calls++;
    }
}

/* ---------------- Phase 3: CPU scheduling ---------------- */

/* Order the jobs and compute their times. Both algorithms run the jobs one
 * after another on one imaginary CPU (a user-space simulation).
 *   FCFS: first come, first served = the order the files were given.
 *   SJF : shortest job first       = the smallest file first (non-preemptive). */
static void schedule(struct job *jobs, int n, const char *algo)
{
    if (strcmp(algo, "sjf") == 0) {          /* insertion sort, keeps equal jobs in order */
        for (int i = 1; i < n; i++) {
            struct job key = jobs[i];
            int j = i - 1;
            while (j >= 0 && jobs[j].burst > key.burst) {
                jobs[j + 1] = jobs[j];
                j--;
            }
            jobs[j + 1] = key;
        }
    }

    long clock = 0;                          /* simulated time */
    for (int i = 0; i < n; i++) {
        jobs[i].start = clock > jobs[i].arrival ? clock : jobs[i].arrival;
        jobs[i].finish = jobs[i].start + jobs[i].burst;
        jobs[i].wait = jobs[i].start - jobs[i].arrival;
        jobs[i].turnaround = jobs[i].finish - jobs[i].arrival;
        clock = jobs[i].finish;
    }
}

static void print_schedule(struct job *jobs, int n, const char *algo)
{
    int width = 4;
    for (int i = 0; i < n; i++)
        if ((int)strlen(jobs[i].name) > width)
            width = (int)strlen(jobs[i].name);

    printf("\nSCHEDULE (%s) - time unit = 1 byte of file size\n",
           strcmp(algo, "sjf") == 0 ? "SJF, shortest job first"
                                    : "FCFS, first come first served");
    printf("%5s  %-*s  %7s  %7s  %7s  %7s  %7s  %10s\n", "ORDER", width, "FILE",
           "ARRIVAL", "BURST", "START", "FINISH", "WAIT", "TURNAROUND");
    double sum_wait = 0, sum_turn = 0;
    for (int i = 0; i < n; i++) {
        printf("%5d  %-*s  %7ld  %7ld  %7ld  %7ld  %7ld  %10ld\n", i + 1, width,
               jobs[i].name, jobs[i].arrival, jobs[i].burst, jobs[i].start,
               jobs[i].finish, jobs[i].wait, jobs[i].turnaround);
        sum_wait += (double)jobs[i].wait;
        sum_turn += (double)jobs[i].turnaround;
    }
    printf("Average waiting time = %.1f, average turnaround time = %.1f\n\n",
           sum_wait / n, sum_turn / n);
}

/* Scan the files: every file becomes a job; with a scheduler (fcfs or sjf)
 * the jobs are ordered first. One child process per job (fork + execvp),
 * results through pipes, waitpid for every child, then the report.
 * sched = NULL means no scheduling: the files run in the order given. */
static void scan(char **files, int nfiles, char *pattern, char *delay,
                 char *threads, char *sched, int unsafe)
{
    /* The job list is allocated with malloc and freed at the end. */
    struct job *jobs = my_malloc((size_t)nfiles * sizeof *jobs);
    if (jobs == NULL)
        return;                              /* allocation failed: nothing started */

    for (int i = 0; i < nfiles; i++) {
        struct stat st;
        memset(&jobs[i], 0, sizeof jobs[i]);
        jobs[i].name = files[i];
        jobs[i].arrival = 0;                 /* all files are submitted together */
        jobs[i].burst = (stat(files[i], &st) == 0) ? (long)st.st_size : 0;
    }

    if (sched != NULL) {                     /* Phase 3: decide the order */
        schedule(jobs, nfiles, sched);
        print_schedule(jobs, nfiles, sched);
    }

    printf("[parent] PID=%d\n", (int)getpid());

    /* ---------------- LOOP 1: launch, in job order (never waits) ---------------- */
    for (int i = 0; i < nfiles; i++) {
        int fd[2];

        fflush(stdout);                      /* else the child copies the buffer */

        if (pipe(fd) < 0) {                  /* fd[0] = read end, fd[1] = write end */
            perror("pipe");
            nfiles = i;                      /* use only the children started */
            break;
        }

        pid_t pid = fork();                  /* creates the child */
        if (pid < 0) {
            perror("fork");
            close(fd[0]);
            close(fd[1]);
            nfiles = i;
            break;
        }

        if (pid == 0) {
            /* ---------- CHILD ---------- */
            for (int j = 0; j < i; j++)      /* pipes of earlier children */
                close(jobs[j].read_fd);
            close(fd[0]);                    /* the child never reads its pipe */
            dup2(fd[1], STDOUT_FILENO);      /* stdout now goes into the pipe */
            close(fd[1]);

            char *args[10];                  /* fcount file [-p pat] [-d secs] [-t n] [-u] NULL */
            int a = 0;
            args[a++] = "fcount";
            args[a++] = jobs[i].name;
            if (pattern != NULL) {
                args[a++] = "-p";
                args[a++] = pattern;
            }
            if (delay != NULL) {
                args[a++] = "-d";
                args[a++] = delay;
            }
            if (threads != NULL) {
                args[a++] = "-t";
                args[a++] = threads;
            }
            if (unsafe)
                args[a++] = "-u";
            args[a] = NULL;
            execvp("./fcount", args);        /* the child becomes fcount */

            perror("execvp");                /* only reached if exec failed */
            _exit(127);                      /* _exit: no buffer flush */
        }

        /* ---------- PARENT ---------- */
        close(fd[1]);                        /* IMPORTANT: else we never see EOF */
        jobs[i].pid = pid;
        jobs[i].read_fd = fd[0];
        printf("[parent] launched child PID=%d for %s\n", (int)pid, jobs[i].name);
    }

    /* ---------------- LOOP 2: collect (in job order) ---------------- */
    for (int i = 0; i < nfiles; i++) {
        struct result *r = &jobs[i].res;
        int status = 0;

        /* A small malloc'd buffer holds the one result line of this child. */
        char *line = my_malloc(LINE_BYTES);

        memset(r, 0, sizeof *r);
        r->matches = -1;
        snprintf(r->note, sizeof r->note, "unknown status");

        /* Read the one result line (until EOF), then close the pipe. */
        FILE *in = (line != NULL) ? fdopen(jobs[i].read_fd, "r") : NULL;
        if (in != NULL) {
            if (fgets(line, LINE_BYTES, in) == NULL)
                line[0] = '\0';
            fclose(in);
        } else {
            if (line != NULL)
                line[0] = '\0';
            close(jobs[i].read_fd);
        }

        waitpid(jobs[i].pid, &status, 0);    /* wait for this child, no zombie */

        printf("[parent] reaped child PID=%d status=", (int)jobs[i].pid);

        if (WIFEXITED(status)) {
            int code = WEXITSTATUS(status);
            if (code == 0 && line != NULL) {
                sscanf(line, "%ld %ld %ld %ld",
                       &r->lines, &r->words, &r->chars, &r->matches);
                r->ok = 1;
                snprintf(r->note, sizeof r->note, "OK");
                printf("exit 0\n");
            } else {
                if (code == 0)
                    snprintf(r->note, sizeof r->note, "parascan is out of memory");
                else if (code == 1)
                    snprintf(r->note, sizeof r->note, "file could not be opened");
                else if (code == 4)
                    snprintf(r->note, sizeof r->note, "child is out of memory");
                else if (code == 127)
                    snprintf(r->note, sizeof r->note, "exec failed (is fcount built?)");
                else
                    snprintf(r->note, sizeof r->note, "child exited with code %d", code);
                printf("exit %d (%s)\n", code, r->note);
            }
        } else if (WIFSIGNALED(status)) {
            snprintf(r->note, sizeof r->note, "killed by signal %d", WTERMSIG(status));
            printf("%s\n", r->note);
        } else {
            printf("%s\n", r->note);
        }

        my_free(line);                       /* the line is no longer needed */
    }

    /* ---------------- REPORT, in the order of the jobs ---------------- */
    int width = 4;                           /* width of the FILE column */
    for (int i = 0; i < nfiles; i++)
        if ((int)strlen(jobs[i].name) > width)
            width = (int)strlen(jobs[i].name);

    long sum_lines = 0, sum_words = 0, sum_chars = 0, sum_matches = -1;
    printf("\n%-*s  %8s  %8s  %8s  %8s  %s\n", width, "FILE", "LINES",
           "WORDS", "CHARS", "MATCHES", "STATUS");
    for (int i = 0; i < nfiles; i++) {
        struct result *r = &jobs[i].res;
        if (r->ok) {
            char m[24] = "-";
            if (r->matches >= 0)
                snprintf(m, sizeof m, "%ld", r->matches);
            printf("%-*s  %8ld  %8ld  %8ld  %8s  %s\n", width, jobs[i].name,
                   r->lines, r->words, r->chars, m, r->note);
            sum_lines += r->lines;           /* statistics over all files */
            sum_words += r->words;
            sum_chars += r->chars;
            if (r->matches >= 0)
                sum_matches = (sum_matches < 0 ? 0 : sum_matches) + r->matches;
        } else {
            printf("%-*s  %8s  %8s  %8s  %8s  ERROR: %s\n", width, jobs[i].name,
                   "-", "-", "-", "-", r->note);
        }
    }

    char t[24] = "-";
    if (sum_matches >= 0)
        snprintf(t, sizeof t, "%ld", sum_matches);
    printf("%-*s  %8ld  %8ld  %8ld  %8s\n", width, "TOTAL", sum_lines,
           sum_words, sum_chars, t);

    my_free(jobs);                           /* the job list is no longer needed */
    jobs = NULL;

    if (sched != NULL)                       /* Phase 3: show that nothing leaked */
        printf("[memory] malloc calls=%d, free calls=%d, bytes allocated=%ld\n",
               malloc_calls, free_calls, bytes_allocated);
}

/* ---------------- menu mode ---------------- */

/* Print a prompt and read one line (without the newline).
 * Returns 0 when the input ends (Ctrl+D). */
static int ask(const char *prompt, char *buf, int size)
{
    printf("%s", prompt);
    fflush(stdout);
    if (fgets(buf, size, stdin) == NULL)
        return 0;
    buf[strcspn(buf, "\n")] = '\0';
    return 1;
}

/* Type text into a file. mode "w" = new file, "a" = add to the end. */
static void type_lines(const char *name, const char *mode)
{
    FILE *fp = fopen(name, mode);
    if (fp == NULL) {
        perror(name);
        return;
    }
    printf("Type your text. A line with only a dot (.) finishes.\n");
    char line[1024];
    while (fgets(line, sizeof line, stdin) != NULL) {
        if (strcmp(line, ".\n") == 0)
            break;
        fputs(line, fp);
    }
    fclose(fp);
    printf("Saved %s\n", name);
}

/* Print a file with line numbers. */
static void view_file(const char *name)
{
    FILE *fp = fopen(name, "r");
    if (fp == NULL) {
        perror(name);
        return;
    }
    char line[4096];
    int n = 0;
    while (fgets(line, sizeof line, fp) != NULL) {
        printf("%3d  %s", ++n, line);
        if (strchr(line, '\n') == NULL)
            printf("\n");
    }
    fclose(fp);
}

/* Replace one line. The new text goes to a temporary file first, then
 * rename() puts it in place, so the original is never half-written. */
static void replace_line(const char *name)
{
    char num[32], text[1024], tmpname[300], line[4096];
    FILE *in = fopen(name, "r");
    if (in == NULL) {
        perror(name);
        return;
    }
    if (!ask("Line number to replace: ", num, sizeof num) ||
        !ask("New text: ", text, sizeof text)) {
        fclose(in);
        return;
    }
    int target = atoi(num);
    snprintf(tmpname, sizeof tmpname, "%s.tmp", name);
    FILE *out = fopen(tmpname, "w");
    if (out == NULL) {
        perror(tmpname);
        fclose(in);
        return;
    }
    int n = 0, found = 0;
    while (fgets(line, sizeof line, in) != NULL) {
        n++;
        if (n == target) {
            fprintf(out, "%s\n", text);
            found = 1;
        } else {
            fputs(line, out);
        }
    }
    fclose(in);
    fclose(out);
    if (!found) {
        remove(tmpname);
        printf("The file has no line %d\n", target);
        return;
    }
    rename(tmpname, name);
    printf("Line %d replaced\n", target);
}

/* Open a file in a text editor (nano, or the one in $EDITOR). The editor
 * runs in a child process: fork, then execlp, and the parent waits for it. */
static void open_editor(const char *name)
{
    char *editor = getenv("EDITOR");
    if (editor == NULL || editor[0] == '\0')
        editor = "nano";

    fflush(stdout);
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return;
    }
    if (pid == 0) {
        execlp(editor, editor, name, (char *)NULL);
        execlp("vi", "vi", name, (char *)NULL);      /* editor missing: try vi */
        perror("editor");
        _exit(127);
    }
    waitpid(pid, NULL, 0);                           /* wait until you close it */
}

static int compare_names(const void *a, const void *b)
{
    return strcmp((const char *)a, (const char *)b);
}

/* Fill names[] with the files of a folder: regular files only, not hidden,
 * not executable (so the programs parascan and fcount are skipped).
 * The names are sorted. Returns how many were found. */
static int collect_files(const char *folder, char names[][NAME_LEN], int max)
{
    DIR *dir = opendir(folder);
    if (dir == NULL) {
        perror(folder);
        return 0;
    }
    int n = 0;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL && n < max) {
        char path[NAME_LEN];
        struct stat st;

        if (entry->d_name[0] == '.')
            continue;                                 /* hidden, . and .. */
        if (strcmp(folder, ".") == 0)
            snprintf(path, sizeof path, "%.250s", entry->d_name);
        else
            snprintf(path, sizeof path, "%.40s/%.250s", folder, entry->d_name);
        if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) ||
            (st.st_mode & S_IXUSR) != 0)
            continue;
        snprintf(names[n++], NAME_LEN, "%s", path);
    }
    closedir(dir);
    qsort(names, n, NAME_LEN, compare_names);
    return n;
}

/* Show the names of the files in a folder. */
static void list_files(void)
{
    char folder[128];
    char names[MAX_FILES][NAME_LEN];

    if (!ask("Folder (Enter for the current folder): ", folder, sizeof folder))
        return;
    if (folder[0] == '\0')
        strcpy(folder, ".");
    int n = collect_files(folder, names, MAX_FILES);
    if (n == 0) {
        printf("No files found\n");
        return;
    }
    printf("Files in %s:\n", folder);
    for (int i = 0; i < n; i++)
        printf("%3d  %s\n", i + 1, names[i]);
}

/* Ask for a scheduling algorithm. Returns "fcfs", "sjf" or NULL (none). */
static char *ask_sched(void)
{
    char buf[16];

    if (!ask("Scheduling: fcfs or sjf (Enter for none): ", buf, sizeof buf))
        return NULL;
    if (strcmp(buf, "fcfs") == 0)
        return "fcfs";
    if (strcmp(buf, "sjf") == 0)
        return "sjf";
    if (buf[0] != '\0')
        printf("Unknown scheduler, running without one\n");
    return NULL;
}

/* Scan every file of a folder, with a pattern and a thread count. */
static void scan_all(void)
{
    char folder[128], pat[128], thr[16];
    char names[MAX_FILES][NAME_LEN];
    char *list[MAX_FILES];

    if (!ask("Folder to scan (Enter for the current folder): ", folder, sizeof folder))
        return;
    if (folder[0] == '\0')
        strcpy(folder, ".");
    int n = collect_files(folder, names, MAX_FILES);
    if (n == 0) {
        printf("No files found\n");
        return;
    }
    printf("Found %d file(s):\n", n);
    for (int i = 0; i < n; i++) {
        printf("%3d  %s\n", i + 1, names[i]);
        list[i] = names[i];
    }
    ask("Pattern (Enter for none): ", pat, sizeof pat);
    ask("Worker threads (Enter for 1): ", thr, sizeof thr);
    scan(list, n, pat[0] ? pat : NULL, NULL, thr[0] ? thr : NULL, ask_sched(), 0);
}

/* Ask for the files, a pattern and a thread count, then scan. */
static void scan_from_menu(void)
{
    char list[1024], pat[128], thr[16];
    char *names[MAX_FILES];
    int n = 0;

    if (!ask("Files to scan (separated by spaces): ", list, sizeof list))
        return;
    for (char *w = strtok(list, " "); w != NULL && n < MAX_FILES;
         w = strtok(NULL, " "))
        names[n++] = w;
    if (n == 0) {
        printf("No files given\n");
        return;
    }
    ask("Pattern (Enter for none): ", pat, sizeof pat);
    ask("Worker threads (Enter for 1): ", thr, sizeof thr);
    scan(names, n, pat[0] ? pat : NULL, NULL, thr[0] ? thr : NULL, ask_sched(), 0);
}

static void menu(void)
{
    char choice[16], name[256], answer[16];

    for (;;) {
        printf("\n===== ParaScan =====\n"
               "1) Type a new file\n"
               "2) Add lines to a file\n"
               "3) Replace a line in a file\n"
               "4) View a file\n"
               "5) Scan files (parallel processes)\n"
               "6) Open a file in a text editor\n"
               "7) List the files in a folder\n"
               "8) Scan ALL the files in a folder\n"
               "0) Exit\n");
        if (!ask("Choose an option: ", choice, sizeof choice) ||
            strcmp(choice, "0") == 0)
            break;

        if (strcmp(choice, "5") == 0) {
            scan_from_menu();
        } else if (strcmp(choice, "7") == 0) {
            list_files();
        } else if (strcmp(choice, "8") == 0) {
            scan_all();
        } else if (strlen(choice) == 1 &&
                   ((choice[0] >= '1' && choice[0] <= '4') || choice[0] == '6')) {
            if (!ask("File name: ", name, sizeof name))
                break;
            if (name[0] == '\0') {
                printf("No file name given\n");
                continue;
            }
            if (choice[0] == '1') {
                FILE *t = fopen(name, "r");           /* does it exist? */
                if (t != NULL) {
                    fclose(t);
                    if (!ask("File exists. Overwrite? (y/n): ", answer, sizeof answer))
                        break;
                    if (answer[0] != 'y' && answer[0] != 'Y')
                        continue;
                }
                type_lines(name, "w");
            } else if (choice[0] == '2') {
                type_lines(name, "a");
            } else if (choice[0] == '3') {
                replace_line(name);
            } else if (choice[0] == '6') {
                open_editor(name);
            } else {
                view_file(name);
            }
        } else {
            printf("Invalid option\n");
        }
    }
}

int main(int argc, char *argv[])
{
    if (argc == 1) {                         /* no arguments: menu mode */
        menu();
        return 0;
    }

    char *pattern = NULL;
    char *delay = NULL;
    char *threads = NULL;
    char *sched = NULL;                      /* "fcfs", "sjf" or NULL (none) */
    int unsafe = 0;
    int first = 1;                           /* index of the first file */

    /* Options come first: -p pattern, -d seconds, -t threads, -s algorithm, -u. */
    while (first < argc) {
        if (strcmp(argv[first], "-u") == 0) {
            unsafe = 1;
            first += 1;
        } else if (first + 1 < argc && strcmp(argv[first], "-p") == 0) {
            pattern = argv[first + 1];
            first += 2;
        } else if (first + 1 < argc && strcmp(argv[first], "-d") == 0) {
            delay = argv[first + 1];
            first += 2;
        } else if (first + 1 < argc && strcmp(argv[first], "-t") == 0) {
            threads = argv[first + 1];
            first += 2;
        } else if (first + 1 < argc && strcmp(argv[first], "-s") == 0) {
            sched = argv[first + 1];
            if (strcmp(sched, "fcfs") != 0 && strcmp(sched, "sjf") != 0) {
                fprintf(stderr, "parascan: unknown scheduler '%s' (use fcfs or sjf)\n", sched);
                return 1;
            }
            first += 2;
        } else {
            break;
        }
    }

    char **files = argv + first;
    int nfiles = argc - first;
    if (nfiles < 1 || files[0][0] == '-') {
        usage();
        return 1;
    }

    scan(files, nfiles, pattern, delay, threads, sched, unsafe);
    return 0;
}