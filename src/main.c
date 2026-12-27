/* Attune's binary: "q2-attune serve", run's, serves the page. */
#include "attune.h"
#include <string.h>

int main(int argc, char **argv) {
    return argc == 2 && !strcmp(argv[1], "serve") ? serve_main() : 2;
}
