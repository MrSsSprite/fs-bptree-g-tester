#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE 1
#include "guarded.h"
#include "guard_buffer.h"
#include "harness.h"
#include "scenarios.h"
#include "unity.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum phase { SETUP, INSERTION, RETURN_CODE, LIVE, PERSISTED, CLEANUP };
enum event_kind { PHASE, ASSERTION, RESULT };
enum { EXIT_SETUP = 20, EXIT_RETURN = 21, EXIT_OBSERVER = 22, EXIT_CLEANUP = 23,
       EXIT_PROTOCOL = 24, TIMEOUT_MS = 5000 };
struct event { int kind, phase; struct insert_counts counts; };
static const char *phase_names[] = {
    "setup", "insertion", "return-code", "live-observer", "persisted-observer", "cleanup"
};
static const char *scenario_names[] = {"creation", "nonfull", "full", "duplicate"};
static struct guarded_buffer inputs[2];
static int read_fd = -1, write_fd = -1, log_fd = -1;
static pid_t running = -1;
static _Bool is_child, child_lite;
static _Bool owns_directory, retention_reported;
static unsigned child_scenario;
static int current_phase = SETUP, first_assertion = -1;
static char directory[PATH_MAX], scenario[160];

static void send_event(const struct event *event)
{
    const unsigned char *bytes = (const unsigned char *)event;
    size_t sent = 0;
    while (sent < sizeof *event) {
        ssize_t n = write(write_fd, bytes + sent, sizeof *event - sent);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) _exit(EXIT_PROTOCOL);
        sent += (size_t)n;
    }
}

static void child_phase(const char *phase)
{
    struct event event = {0};
    if (!strcmp(phase, "failure")) {
        if (first_assertion < 0) first_assertion = current_phase;
        event.kind = ASSERTION;
    } else {
        for (size_t i = 0; i < sizeof phase_names / sizeof *phase_names; i++)
            if (!strcmp(phase, phase_names[i])) current_phase = (int)i;
        event.kind = PHASE;
    }
    event.phase = current_phase;
    send_event(&event);
    printf("guarded: %s phase=%s\n", scenario, phase);
    if (!strcmp(phase, "insertion")) {
        /* The model already includes the intended operation. Persist its
         * expectation and attempted bytes BEFORE the target can signal. */
        insert_save_expected();
        fputs("guarded input: key=", stdout);
        size_t key = insert_state.model.key_size, value = insert_state.model.value_size;
        for (size_t i = 0; i < key; i++) printf("%02x", insert_state.input_copy[i]);
        fputs(" value=", stdout);
        for (size_t i = 0; i < value; i++) printf("%02x", insert_state.input_copy[key + i]);
        fputc('\n', stdout);
    }
    fflush(stdout);
}

static int compare_three(const void *left, const void *right)
{
    int status = memcmp(left, right, 3);
    return status < 0 ? -17 : status > 0 ? 31 : 0;
}

static void child_body(void)
{
    struct insert_config config = {{128, 3, 7, child_lite}, 4096,
                                   compare_three, "bytes-nonunit", 0};
    unsigned char key[3] = {0x80, 0, 8}, value[7];
    insert_phase("setup");
    insert_begin(scenario, &config);
    if (!child_scenario) insert_create();
    else {
        size_t capacity = (config.layout.node_size - 64) /
                          (config.layout.key_size + config.layout.value_size);
        size_t records = child_scenario == 1 ? 2 : capacity;
        struct temp_occupancy root = {NULL, 0, (uint32_t)records};
        struct temp_image_shape shape = {1, &root, 1};
        for (size_t i = 0; i < records; i++) {
            key[2] = (unsigned char)(i * 16);
            for (size_t j = 0; j < sizeof value; j++) value[j] = (unsigned char)(0x41 + i + j);
            insert_seed_record(key, value);
        }
        insert_generate(&shape);
    }
    insert_phase("setup");
    key[2] = child_scenario == 3 ? 32 : 8;
    memset(value, 0xee, sizeof value);
    insert_require(guarded_buffer_create(&inputs[0], key, sizeof key) == 0,
                   "guarded key setup failed: %s", strerror(errno));
    insert_require(guarded_buffer_create(&inputs[1], value, sizeof value) == 0,
                   "guarded value setup failed: %s", strerror(errno));
    insert_apply(inputs[0].data, inputs[1].data);
    insert_phase("cleanup");
    int key_status = guarded_buffer_destroy(&inputs[0]);
    int value_status = guarded_buffer_destroy(&inputs[1]);
    insert_require(!key_status && !value_status, "unmap guarded input buffers failed");
    insert_check_live(); /* mappings are gone: the record must own its bytes */
    insert_finish();
}

static int exit_for(int phase)
{
    if (phase == SETUP) return EXIT_SETUP;
    if (phase == INSERTION || phase == RETURN_CODE) return EXIT_RETURN;
    if (phase == LIVE || phase == PERSISTED) return EXIT_OBSERVER;
    return EXIT_CLEANUP;
}

static void child_run(void)
{
    is_child = 1;
    close(read_fd); read_fd = -1;
    if (dup2(log_fd, STDOUT_FILENO) < 0 || dup2(log_fd, STDERR_FILENO) < 0)
        _exit(EXIT_SETUP);
    close(log_fd); log_fd = -1;
    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    struct rlimit core_limit = {0, 0};
    if (setrlimit(RLIMIT_CORE, &core_limit)) _exit(EXIT_SETUP);
    insert_phase_callback = child_phase;
    insert_work_dir = directory;
    current_phase = SETUP;
    first_assertion = -1;
    struct insert_counts before, after;
    insert_counts_read(&before);
    UnityBegin("guarded child");
    UnityDefaultTestRun(child_body, scenario, __LINE__);
    int failed = UnityEnd();
    insert_counts_read(&after);
    struct event event = {0};
    event.kind = RESULT;
    event.phase = first_assertion >= 0 ? first_assertion : current_phase;
#define DELTA(field) event.counts.field = after.field - before.field
    DELTA(cases); DELTA(operations); DELTA(inserted); DELTA(duplicates);
    DELTA(live_checks); DELTA(checkpoints); DELTA(errors);
#undef DELTA
    send_event(&event);
    fflush(NULL);
    _exit(failed ? exit_for(event.phase) : 0);
}

static int64_t milliseconds(void)
{
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time)) return -1;
    return (int64_t)time.tv_sec * 1000 + time.tv_nsec / 1000000;
}

static void terminate_child(void)
{
    if (running <= 0) return;
    (void)kill(running, SIGKILL);
    while (waitpid(running, NULL, 0) < 0 && errno == EINTR) { }
    running = -1;
}

void insert_guarded_cleanup(void)
{
    if (is_child) {
        insert_phase("cleanup");
        int a = guarded_buffer_destroy(&inputs[0]);
        int b = guarded_buffer_destroy(&inputs[1]);
        insert_require(!a && !b, "guarded teardown could not release input mappings");
    } else {
        terminate_child();
        if (read_fd >= 0) close(read_fd);
        if (write_fd >= 0) close(write_fd);
        if (log_fd >= 0) close(log_fd);
        read_fd = write_fd = log_fd = -1;
        if (owns_directory && !retention_reported)
            fprintf(stderr, "insert: retained guarded case %s\n", directory);
        owns_directory = 0;
    }
}

static void run_one(unsigned which, _Bool lite)
{
    insert_prepare_workdir();
    snprintf(scenario, sizeof scenario, "guard-%s-%s", scenario_names[which], lite ? "lite" : "normal");
    int length = snprintf(directory, sizeof directory, "%s/guard-XXXXXX", insert_work_dir);
    insert_require(length > 0 && (size_t)length < sizeof directory, "guarded work path too long");
    insert_require(mkdtemp(directory) != NULL, "guarded directory setup: %s", strerror(errno));
    owns_directory = 1;
    retention_reported = 0;
    char log_path[PATH_MAX];
    length = snprintf(log_path, sizeof log_path, "%s/child.log", directory);
    insert_require(length > 0 && (size_t)length < sizeof log_path, "guarded log path too long");
    log_fd = open(log_path, O_CREAT | O_EXCL | O_WRONLY, 0600);
    insert_require(log_fd >= 0, "guarded log setup: %s", strerror(errno));
    int descriptors[2];
    insert_require(pipe(descriptors) == 0, "guarded pipe setup: %s", strerror(errno));
    read_fd = descriptors[0]; write_fd = descriptors[1];
    int flags = fcntl(read_fd, F_GETFL);
    insert_require(flags >= 0 && fcntl(read_fd, F_SETFL, flags | O_NONBLOCK) == 0,
                   "guarded pipe setup: %s", strerror(errno));
    child_scenario = which; child_lite = lite;
    fflush(NULL);
    int64_t started = milliseconds();
    insert_require(started >= 0, "guarded monotonic clock unavailable");
    running = fork();
    insert_require(running >= 0, "guarded fork setup: %s", strerror(errno));
    if (running == 0) child_run();
    close(write_fd); write_fd = -1;
    close(log_fd); log_fd = -1;
    int status = 0, phase = SETUP, assertion = -1, error = 0;
    _Bool exited = 0, eof = 0, timed_out = 0, got_result = 0;
    struct event event, result = {0};
    size_t received = 0;
    while (!exited || !eof) {
        int64_t now = milliseconds();
        if (now < 0) { error = EIO; break; }
        if (now - started >= TIMEOUT_MS) { timed_out = 1; break; }
        struct pollfd fd = {read_fd, POLLIN | POLLHUP, 0};
        int polled = poll(eof ? NULL : &fd, eof ? 0 : 1, 20);
        if (polled < 0 && errno != EINTR) { error = errno; break; }
        if (!eof && polled > 0) for (;;) {
            ssize_t n = read(read_fd, (unsigned char *)&event + received, sizeof event - received);
            if (n < 0 && errno == EINTR) continue;
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
            if (n < 0) { error = errno; break; }
            if (!n) { eof = 1; if (received) error = EIO; break; }
            received += (size_t)n;
            if (received != sizeof event) continue;
            received = 0;
            if (event.phase < SETUP || event.phase > CLEANUP) { error = EIO; break; }
            if (event.kind == PHASE) phase = event.phase;
            else if (event.kind == ASSERTION) {
                if (assertion < 0) assertion = event.phase;
            } else if (event.kind == RESULT && !got_result) {
                result = event; got_result = 1;
            } else { error = EIO; break; }
        }
        if (error) break;
        if (!exited) {
            pid_t waited = waitpid(running, &status, WNOHANG);
            if (waited > 0) { exited = 1; running = -1; }
            else if (waited < 0 && errno != EINTR) { error = errno; break; }
        }
    }
    if (timed_out || error) terminate_child();
    close(read_fd); read_fd = -1;
    if (got_result) insert_counts_add(&result.counts);
    int exit_code = exited && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    int signal_code = exited && WIFSIGNALED(status) ? WTERMSIG(status) : 0;
    int failed_phase = signal_code || timed_out ? phase : assertion >= 0 ? assertion : phase;
    if (!error && !timed_out && !signal_code && exit_code == 0 && got_result) {
        insert_require(unlink(log_path) == 0 && rmdir(directory) == 0,
                       "guarded successful-case cleanup: %s", strerror(errno));
        directory[0] = '\0';
        owns_directory = 0;
        return;
    }
    int category_code = exit_code;
    /* A fatal harness cleanup can exit before sending RESULT. Its last
     * reported phase still identifies the failing stage. Protocol exits and
     * missing reports from otherwise successful children stay distinct. */
    if (exit_code > 0 && exit_code != EXIT_PROTOCOL &&
        (exit_code < EXIT_SETUP || exit_code > EXIT_CLEANUP))
        category_code = exit_for(failed_phase);
    const char *category = timed_out ? "timeout" : signal_code ? "signal" :
        error ? "supervision" : category_code == EXIT_SETUP ? "setup" :
        category_code == EXIT_RETURN ? "insertion-return" : category_code == EXIT_OBSERVER ? "observer" :
        category_code == EXIT_CLEANUP ? "cleanup" : !got_result ? "supervision" : "child";
    char report_path[PATH_MAX];
    length = snprintf(report_path, sizeof report_path, "%s/status.json", directory);
    if (length > 0 && (size_t)length < sizeof report_path) {
        FILE *out = fopen(report_path, "w");
        if (out) {
            fprintf(out, "{\"scenario\":\"%s\",\"category\":\"%s\",\"phase\":\"%s\","
                         "\"exit\":%d,\"signal\":%d,\"timeout\":%s,\"errno\":%d}\n",
                    scenario, category, phase_names[failed_phase], exit_code, signal_code,
                    timed_out ? "true" : "false", error);
            fclose(out);
        }
    }
    fprintf(stderr, "insert: retained guarded case %s\n", directory);
    retention_reported = 1;
    insert_require(0, "guarded %s: %s during %s (exit=%d signal=%d timeout=%d); see %s",
                   scenario, category, phase_names[failed_phase], exit_code, signal_code,
                   timed_out, log_path);
}

void test_insert_guarded(void)
{
    for (unsigned lite = 0; lite < 2; lite++) {
        if (insert_scenario_layout >= 0 && lite != (unsigned)insert_scenario_layout) continue;
        for (unsigned which = 0; which < sizeof scenario_names / sizeof *scenario_names; which++)
            run_one(which, lite);
    }
}
