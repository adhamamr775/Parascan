/*
 * fcount - worker program (Phase 2). parascan's children exec() into this.
 *
 * Usage: fcount <file> [-p pattern] [-d seconds] [-t threads] [-u]
 *
 * Inside this process there are TWO stages joined by a shared buffer:
 *
 *   reader (main thread)  --->  buffer of lines  --->  N worker threads
 *       puts lines in            (16 slots,             take a line, count it,
 *                                 malloc'd)             add to shared totals
 *
 * Synchronization:
 *   - two semaphores count the empty and the full slots of the buffer
 *     (the reader waits when it is full, workers wait when it is empty);
 *   - buf_lock (mutex) protects the buffer positions;
 *   - result_lock (mutex) protects the shared totals.
 *   -u skips result_lock on purpose, to DEMONSTRATE a race (wrong totals).
 *
 * stdout (the pipe to the parent) gets exactly ONE line: lines words chars matches
 * stderr gets the log lines.
 * Exit codes: 0 = success, 1 = file could not be opened, 2 = bad usage,
 *             3 = could not create a thread, 4 = out of memory.
 */
#include <ctype.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define BUF_SLOTS  16                  /* lines the buffer can hold */
#define LINE_SIZE  4096                /* longest chunk of a line */
#define MAX_THREADS 16

struct slot {
    char text[LINE_SIZE];
    int last;                          /* 1 = "no more lines" marker */
};

/* ---- shared data ---- */
static struct slot *buffer;            /* the shared buffer (malloc, BUF_SLOTS slots) */
static int in_pos = 0;                 /* where the reader puts the next line */
static int out_pos = 0;                /* where a worker takes the next line */
static sem_t empty_slots;              /* how many slots are free */
static sem_t full_slots;               /* how many slots hold a line */
static pthread_mutex_t buf_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t result_lock = PTHREAD_MUTEX_INITIALIZER;

static long total_lines = 0, total_words = 0, total_chars = 0, total_matches = 0;
static long lines_done[MAX_THREADS];   /* each worker writes only its own slot */

static char *pattern = NULL;
static int unsafe = 0;                 /* 1 = skip result_lock (demo only) */

/* Reader: put one line into the buffer. */
static void put(const char *text, int last)
{
    sem_wait(&empty_slots);            /* wait for a free slot */
    pthread_mutex_lock(&buf_lock);
    strcpy(buffer[in_pos].text, text);
    buffer[in_pos].last = last;
    in_pos = (in_pos + 1) % BUF_SLOTS;
    pthread_mutex_unlock(&buf_lock);
    sem_post(&full_slots);             /* tell the workers there is a line */
}

/* Worker: take one line out of the buffer (copied, so it can be used
 * after the lock is released). */
static void get(struct slot *dst)
{
    sem_wait(&full_slots);             /* wait for a line */
    pthread_mutex_lock(&buf_lock);
    strcpy(dst->text, buffer[out_pos].text);
    dst->last = buffer[out_pos].last;
    out_pos = (out_pos + 1) % BUF_SLOTS;
    pthread_mutex_unlock(&buf_lock);
    sem_post(&empty_slots);            /* the slot is free again */
}

/* Worker thread: count lines taken from the buffer until the marker. */
static void *worker(void *arg)
{
    int id = *(int *)arg;
    struct slot s;

    for (;;) {
        get(&s);
        if (s.last)
            break;

        long lines = 0, words = 0, chars = 0, matches = 0;
        int in_word = 0;

        for (char *p = s.text; *p != '\0'; p++) {
            chars++;
            if (*p == '\n')
                lines++;
            if (isspace((unsigned char)*p))
                in_word = 0;
            else if (in_word == 0) {
                in_word = 1;
                words++;
            }
        }
        if (pattern != NULL) {
            char *p = s.text;
            while ((p = strstr(p, pattern)) != NULL) {
                matches++;
                p += strlen(pattern);  /* matches do not overlap */
            }
        }

        /* Add this line's counts to the shared totals. */
        if (!unsafe)
            pthread_mutex_lock(&result_lock);
        total_lines += lines;
        total_words += words;
        total_chars += chars;
        total_matches += matches;
        if (!unsafe)
            pthread_mutex_unlock(&result_lock);

        lines_done[id]++;
    }
    return NULL;
}

int main(int argc, char *argv[])
{
    int delay = 0;
    int nthreads = 1;

    /* 1. Read the arguments. */
    if (argc < 2) {
        fprintf(stderr,
                "usage: fcount <file> [-p pattern] [-d seconds] [-t threads] [-u]\n");
        return 2;
    }
    char *file = argv[1];
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "-u") == 0)
            unsafe = 1;
        else if (i + 1 < argc && strcmp(argv[i], "-p") == 0)
            pattern = argv[++i];
        else if (i + 1 < argc && strcmp(argv[i], "-d") == 0)
            delay = atoi(argv[++i]);
        else if (i + 1 < argc && strcmp(argv[i], "-t") == 0)
            nthreads = atoi(argv[++i]);
    }
    if (pattern != NULL && pattern[0] == '\0')
        pattern = NULL;                      /* empty pattern = no pattern */
    if (nthreads < 1)
        nthreads = 1;
    if (nthreads > MAX_THREADS)
        nthreads = MAX_THREADS;

    /* 2. Log line goes to stderr, because stdout is the pipe. */
    fprintf(stderr, "[child] PID=%d PPID=%d file=%s\n",
            (int)getpid(), (int)getppid(), file);

    /* 3. Optional delay, so the processes can be seen with ps. */
    if (delay > 0)
        sleep(delay);

    /* 4. Open the file. */
    FILE *fp = fopen(file, "r");
    if (fp == NULL) {
        perror(file);
        return 1;
    }

    /* 5. Allocate the shared buffer, then start the worker threads. */
    buffer = malloc(BUF_SLOTS * sizeof *buffer);
    if (buffer == NULL) {
        fprintf(stderr, "[child] PID=%d: out of memory for the buffer\n", (int)getpid());
        fclose(fp);
        return 4;
    }

    sem_init(&empty_slots, 0, BUF_SLOTS);
    sem_init(&full_slots, 0, 0);

    pthread_t threads[MAX_THREADS];
    int ids[MAX_THREADS];
    for (int i = 0; i < nthreads; i++) {
        ids[i] = i;
        if (pthread_create(&threads[i], NULL, worker, &ids[i]) != 0) {
            perror("pthread_create");
            free(buffer);
            fclose(fp);
            return 3;
        }
    }
    fprintf(stderr, "[child] PID=%d started %d worker thread(s)%s\n",
            (int)getpid(), nthreads, unsafe ? " (UNSAFE: no result lock)" : "");

    /* 6. The reader: read the file and put every line in the buffer.
     *    Lines longer than 4095 characters arrive in several pieces. */
    char text[LINE_SIZE];
    while (fgets(text, sizeof text, fp) != NULL)
        put(text, 0);
    for (int i = 0; i < nthreads; i++)       /* one end marker per worker */
        put("", 1);

    /* 7. Wait for the workers to finish. */
    for (int i = 0; i < nthreads; i++)
        pthread_join(threads[i], NULL);
    for (int i = 0; i < nthreads; i++)
        fprintf(stderr, "[worker %d] counted %ld line(s)\n", i, lines_done[i]);

    /* 8. Exactly ONE result line on stdout. */
    printf("%ld %ld %ld %ld\n", total_lines, total_words, total_chars,
           pattern != NULL ? total_matches : -1L);

    free(buffer);                            /* the buffer is no longer needed */
    fclose(fp);
    return 0;
}