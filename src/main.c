/* Attune's binary: "q2-attune serve DIR", run's, serves the page; with $Q2_URI set, Q2 Pod is
 * running it for a screen row: Tuning's or Calibrate's. */
#include "attune.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv) {
    if (getenv("Q2_URI")) {
        char dir[256] = "";
        /* run from the card's folder by Q2 Pod: the log is there */
        ssize_t n = readlink("/proc/self/exe", dir, sizeof dir - 1);
        char *slash = n > 0 ? (dir[n] = 0, strrchr(dir, '/')) : 0;
        if (slash) *slash = 0;
        paths_init(dir);
        if (!strcmp(getenv("Q2_URI"), "tuning")) return tuning_main(argc, argv);
        if (!strcmp(getenv("Q2_URI"), "calibrate")) return calibrate_main(argc, argv);
        LOG("screen: run for \"%s\", which this version doesn't have", getenv("Q2_URI"));
        return 0;
    }
    if (argc == 3 && !strcmp(argv[1], "serve")) {
        paths_init(argv[2]);
        return serve_main();
    }
    return 2;
}
