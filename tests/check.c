/* Host checks (make check): the page and its replies, and the server over its socket, asked as Q2 Pod
 * asks. */
#include "attune.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static int fails, checks;
#define CHECK(c)                                                                                   \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(c)) ++fails, fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #c);        \
    } while (0)

static char dir[64], reply[REPLY_MAX + 1];
static struct sockaddr_un addr = { .sun_family = AF_UNIX };

static const char *ask_n(const char *req, size_t len) {
    size_t got = serve_reply(req, len, reply);
    CHECK(got < REPLY_MAX); /* not cut */
    reply[got] = 0;
    return reply;
}
static const char *ask(const char *req) { return ask_n(req, strlen(req)); }

static void check_requests(void) {
    static const char BAD[] = "Q2SPOT/1\n0\tbad\tBad request\t\n";
    static char big[REQ_MAX + 2];
    CHECK(!strcmp(ask(""), BAD));
    CHECK(!strcmp(ask("nonsense"), BAD));
    CHECK(!strcmp(ask("Q2SPOT/1\n"), BAD));
    CHECK(!strcmp(ask("Q2SPOT/1\nx1\tmenu\n"), BAD));
    CHECK(!strcmp(ask("Q2SPOT/1\n\tmenu\n"), BAD));
    CHECK(!strcmp(ask("Q2SPOT/1\n7\n"), BAD));
    CHECK(!strcmp(ask("Q2SPOT/1\n7\t\n"), BAD));
    CHECK(!strcmp(ask("Q2SPOT/1\n12345678901\tmenu\n"), BAD));
    CHECK(!strcmp(ask_n("Q2SPOT/1\n7\0menu\n", 16), BAD));
    memset(big, '7', sizeof big), memcpy(big, "Q2SPOT/1\n", 9);
    CHECK(!strcmp(ask_n(big, sizeof big), BAD) && !strcmp(ask_n(big, REQ_MAX), BAD));
    /* what the old page's rows asked for: nothing is done, and the toast says why */
    static const char *const OLD[] = { "apply", "save", "uncal", "pdel\tDefault", "use\tDefault", "menus" };
    for (size_t i = 0; i < sizeof OLD / sizeof *OLD; ++i) {
        char req[64];
        snprintf(req, sizeof req, "Q2SPOT/1\n8\t%s\n", OLD[i]);
        CHECK(!strcmp(ask(req), "Q2SPOT/1\n8\tunsupported\tAttune moved to Ear Lab\t\n"));
    }
}

static void check_page(void) {
    char page[REPLY_MAX + 1];
    strcpy(page, ask("Q2SPOT/1\n4294967295\tmenu\n"));
    CHECK(!strncmp(page, "Q2SPOT/1\n4294967295\tok\t\t\n", 25));
    CHECK(!strcmp(ask("Q2SPOT/1\n4294967295\tmenu\t50\n"), page)); /* with a cursor: the same page */
    CHECK(strstr(page, "\tAttune moved to Ear Lab\t") && strstr(page, "Install or update Ear Lab"));
    const char *open = strstr(page, "Open Ear Lab, then Tuning\tCheck that Profile has your profiles"), *leave = strstr(page, "Then remove Attune");
    CHECK(open && leave && open < leave); /* removing first loses the profiles */
    int rows = 0;
    for (char *line = strchr(strchr(page, '\n') + 1, '\n') + 1, *next; *line; line = next, ++rows) {
        char *field[6] = { 0 };
        int count = 0;
        next = strchr(line, '\n'), *next++ = 0;
        for (char *rest = line; rest && count < 6;) field[count++] = strsep(&rest, "\t");
        CHECK(count == 6 && !strcmp(field[0], "info") && !*field[1] && !*field[4] && !*field[5]);
        CHECK(strlen(field[2]) <= 34 && strlen(field[3]) <= 46); /* they fit the screen */
    }
    CHECK(rows == 4);
}

static pid_t server(const char *idle) {
    setenv("ATTUNE_IDLE_MS", idle, 1);
    pid_t pid = fork();
    if (!pid) _exit(serve_main());
    return pid;
}

static int dial(void) {
    for (int i = 0; i < 100; ++i, usleep(20000)) {
        int sock = socket(AF_UNIX, SOCK_STREAM, 0);
        if (!connect(sock, (struct sockaddr *)&addr, sizeof addr)) return sock;
        close(sock);
    }
    return -1;
}

static void send_ask(int sock, const char *req, int done) {
    size_t got = 0;
    ssize_t count;
    CHECK(sock >= 0 && write(sock, req, strlen(req)) == (ssize_t)strlen(req));
    if (done) shutdown(sock, SHUT_WR);
    while ((count = read(sock, reply + got, sizeof reply - 1 - got)) > 0) got += (size_t)count;
    reply[got] = 0;
    close(sock);
}

static int ended_well(pid_t pid) {
    int status = 1;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) && !WEXITSTATUS(status) && access(addr.sun_path, F_OK);
}

static void check_server(void) {
    pid_t pid = server("1000"); /* ends itself once idle */
    send_ask(dial(), "Q2SPOT/1\n11\tmenu\n", 1);
    CHECK(!strncmp(reply, "Q2SPOT/1\n11\tok\t", 15) && strstr(reply, "Attune moved to Ear Lab"));
    CHECK(ended_well(pid));

    pid = server("60000"); /* and on a TERM at once */
    int gone = dial();
    CHECK(gone >= 0);
    close(gone);                                 /* a page closed before it asked */
    send_ask(dial(), "Q2SPOT/1\n12\tmenu\n", 0); /* never ended: refused after 2 s */
    CHECK(!strcmp(reply, "Q2SPOT/1\n0\tbad\tBad request\t\n"));
    send_ask(dial(), "Q2SPOT/1\n13\tmenu\n", 1);
    CHECK(!strncmp(reply, "Q2SPOT/1\n13\tok\t", 15));
    kill(pid, SIGTERM);
    CHECK(ended_well(pid));

    pid = server("60000"); /* one killed leaves its socket: the next takes its place */
    close(dial());
    kill(pid, SIGKILL), waitpid(pid, 0, 0);
    CHECK(!access(addr.sun_path, F_OK));
    pid = server("60000");
    send_ask(dial(), "Q2SPOT/1\n14\tmenu\n", 1);
    CHECK(!strncmp(reply, "Q2SPOT/1\n14\tok\t", 15));
    kill(pid, SIGTERM);
    CHECK(ended_well(pid));
}

int main(void) {
    snprintf(dir, sizeof dir, "/tmp/attune-check.XXXXXX");
    if (!mkdtemp(dir)) return perror("mkdtemp"), 1;
    setenv("ATTUNE_TMP", dir, 1);
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s/q2-attune.browse.sock", dir);
    alarm(60); /* a server that never answers or ends */
    check_requests();
    check_page();
    check_server();
    CHECK(!rmdir(dir)); /* the server left nothing there */
    printf("%d checks, %d failed\n", checks, fails);
    return !!fails;
}
