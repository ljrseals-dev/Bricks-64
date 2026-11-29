/*
 * BRICK-64 / C64-DOS Simulator
 * A playful DOS-style CLI that emulates the feel of a Commodore 64
 * with a C64-DOS cartridge.
 *
 * Builds cleanly on Linux and macOS (Apple Silicon & Intel).
 *
 * Build:  make
 * Run:    ./c64dos
 * Demo:   ./c64dos --demo
 */

#define _DEFAULT_SOURCE   /* for usleep on Linux */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>   /* strcasecmp – available on both Linux and macOS */
#include <ctype.h>
#include <unistd.h>    /* usleep */

#define VERSION     "1.0"
#define FREE_BLOCKS 202
#define DISK_NAME   "BRICK-64"
#define MAX_LINE    256

typedef struct {
    const char *name;
    const char *type;   /* "PRG", "SEQ", "DEL" */
    int blocks;
    const char *content; /* only for SEQ files */
} FileEntry;

static FileEntry disk[] = {
    { "BRICK-64",   "DEL",  0,  NULL },
    { "HELLO.PRG",  "PRG", 12,  NULL },
    { "README.SEQ", "SEQ", 34,
      "BRICK-64 / C64-DOS\n"
      "==================\n\n"
      "Welcome to the LEGO-style Commodore 64 experience.\n"
      "This is a sequential file living on a simulated 1541.\n\n"
      "Type HELP for available commands.\n"
      "Type BASIC to return to the real (or emulated) BASIC.\n" },
};
static const int disk_count = sizeof(disk) / sizeof(disk[0]);

static const char *banner =
    "\n"
    "┌──────────────────────────────────────┐\n"
    "│ BRICK-64  C64-DOS " VERSION "                │\n"
    "│ 64K RAM   DRIVE 8 READY              │\n"
    "└──────────────────────────────────────┘\n";

static const char *help_text =
    "\n"
    "Available commands:\n"
    "\n"
    "  DIR                 List directory\n"
    "  LOAD\"NAME\",8,1      Load a program\n"
    "  SAVE\"NAME\",8        Save current program\n"
    "  TYPE\"NAME.SEQ\",8    Display sequential file\n"
    "  SCRATCH\"NAME\",8     Delete file\n"
    "  RENAME\"NEW=OLD\",8   Rename file\n"
    "  COPY\"NEW=OLD\",8     Copy file\n"
    "  HEADER\"DISK\",8      Format disk\n"
    "  STATUS              Drive status\n"
    "  INFO LIMITS         Show size / memory limits\n"
    "  HELP                This help\n"
    "  BASIC               Exit to BASIC\n"
    "  RESET               Reboot BRICK-64\n"
    "  EXIT / QUIT         Leave the simulator\n";

static const char *limits_text =
    "\n"
    "PRG MAX: ~202 BLOCKS\n"
    "SEQ MAX: 168656 BYTES\n"
    "REL MAX: 167132 BYTES/DISK\n"
    "BASIC RAM: $0801-$9FFF\n";

/* ---------- helpers ---------- */

static void to_upper(char *s) {
    for (; *s; s++) *s = (char)toupper((unsigned char)*s);
}


/* Extract quoted name from LOAD"NAME",8,1 style */
static int extract_name(const char *arg, char *out, size_t outsz) {
    const char *p = arg;
    while (*p && isspace((unsigned char)*p)) p++;
    if (*p == '"') {
        p++;
        const char *end = strchr(p, '"');
        if (!end) return 0;
        size_t len = (size_t)(end - p);
        if (len >= outsz) len = outsz - 1;
        memcpy(out, p, len);
        out[len] = '\0';
        return 1;
    }
    /* unquoted fallback */
    size_t i = 0;
    while (*p && *p != ',' && !isspace((unsigned char)*p) && i < outsz - 1)
        out[i++] = *p++;
    out[i] = '\0';
    return i > 0;
}

static FileEntry *find_file(const char *name) {
    for (int i = 0; i < disk_count; i++) {
        if (strcasecmp(disk[i].name, name) == 0)
            return &disk[i];
    }
    return NULL;
}

/* ---------- commands ---------- */

static void cmd_dir(void) {
    printf("\n");
    printf("0 \"%-16s\" 64 2A\n", DISK_NAME);
    for (int i = 0; i < disk_count; i++) {
        if (strcmp(disk[i].name, DISK_NAME) == 0) continue;
        printf("%2d \"%-16s\" %s  %d\n",
               disk[i].blocks, disk[i].name, disk[i].type, disk[i].blocks);
    }
    printf("%d BLOCKS FREE\n\n", FREE_BLOCKS);
}

static void cmd_load(const char *name) {
    FileEntry *f = find_file(name);
    if (!f || strcmp(f->type, "PRG") != 0) {
        printf("?FILE NOT FOUND  ERROR\n");
        return;
    }
    printf("LOADING\n");
    usleep(400000);
    printf("READY.\n");
}

static void cmd_type(const char *name) {
    FileEntry *f = find_file(name);
    if (!f || strcmp(f->type, "SEQ") != 0) {
        printf("?FILE NOT FOUND  ERROR\n");
        return;
    }
    printf("\n%s\n", f->content ? f->content : "(empty sequential file)");
}

static void cmd_status(void) {
    printf("0,%s,00,00\n", DISK_NAME);
    printf("%d BLOCKS FREE.\n", FREE_BLOCKS);
}

static void cmd_info_limits(void) {
    printf("%s", limits_text);
}

static void cmd_help(void) {
    printf("%s", help_text);
}

/* ---------- main loop ---------- */

static int process(const char *line) {
    char buf[MAX_LINE];
    strncpy(buf, line, MAX_LINE - 1);
    buf[MAX_LINE - 1] = '\0';

    /* trim leading/trailing space */
    char *p = buf;
    while (*p && isspace((unsigned char)*p)) p++;
    if (*p == 0) return 1;

    char upper[MAX_LINE];
    strncpy(upper, p, MAX_LINE - 1);
    upper[MAX_LINE - 1] = '\0';
    to_upper(upper);

    if (strcmp(upper, "EXIT") == 0 || strcmp(upper, "QUIT") == 0 ||
        strcmp(upper, "BYE") == 0) {
        printf("READY.\n");
        return 0;
    }

    if (strcmp(upper, "RESET") == 0) {
        printf("\n*** BRICK-64 REBOOT ***\n\n");
        usleep(300000);
        printf("%s", banner);
        printf("C64:\\> ");
        fflush(stdout);
        return 1;
    }

    if (strcmp(upper, "BASIC") == 0) {
        printf("\n***** COMMODORE 64 BASIC V2 *****\n\n");
        printf(" 64K RAM SYSTEM  38911 BASIC BYTES FREE\n\n");
        printf("READY.\n");
        printf("(Returning to C64-DOS shell...)\n\n");
        return 1;
    }

    if (strcmp(upper, "DIR") == 0 || strncmp(upper, "DIR ", 4) == 0) {
        cmd_dir();
        return 1;
    }

    if (strncmp(upper, "LOAD", 4) == 0) {
        char name[64];
        if (extract_name(p + 4, name, sizeof(name)))
            cmd_load(name);
        else
            printf("?SYNTAX ERROR\n");
        return 1;
    }

    if (strncmp(upper, "TYPE", 4) == 0) {
        char name[64];
        if (extract_name(p + 4, name, sizeof(name)))
            cmd_type(name);
        else
            printf("?SYNTAX ERROR\n");
        return 1;
    }

    if (strcmp(upper, "STATUS") == 0) {
        cmd_status();
        return 1;
    }

    if (strcmp(upper, "INFO LIMITS") == 0 || strcmp(upper, "INFO") == 0 ||
        strcmp(upper, "LIMITS") == 0) {
        cmd_info_limits();
        return 1;
    }

    if (strcmp(upper, "HELP") == 0 || strcmp(upper, "?") == 0) {
        cmd_help();
        return 1;
    }

    if (strncmp(upper, "SAVE", 4) == 0 || strncmp(upper, "SCRATCH", 7) == 0 ||
        strncmp(upper, "RENAME", 6) == 0 || strncmp(upper, "COPY", 4) == 0 ||
        strncmp(upper, "HEADER", 6) == 0) {
        printf("(Command recognized – simulated only in this demo)\n");
        printf("READY.\n");
        return 1;
    }

    printf("?SYNTAX ERROR\n");
    return 1;
}

static void run_demo(void) {
    printf("%s", banner);
    const char *commands[] = {
        "DIR",
        "LOAD\"HELLO.PRG\",8,1",
        "STATUS",
        "INFO LIMITS",
        "TYPE\"README.SEQ\",8",
        "HELP",
        NULL
    };
    for (int i = 0; commands[i]; i++) {
        printf("C64:\\> %s\n", commands[i]);
        process(commands[i]);
        usleep(600000);
    }
    printf("C64:\\> _\n");
    printf("\n(Demo complete. Run without --demo for interactive mode.)\n");
}

int main(int argc, char *argv[]) {
    if (argc > 1 && (strcmp(argv[1], "--demo") == 0 || strcmp(argv[1], "-d") == 0)) {
        run_demo();
        return 0;
    }

    printf("%s", banner);
    printf("Type HELP for commands, EXIT to quit.\n\n");

    char line[MAX_LINE];
    while (1) {
        printf("C64:\\> ");
        fflush(stdout);
        if (!fgets(line, sizeof(line), stdin)) {
            printf("\nREADY.\n");
            break;
        }
        /* strip trailing newline */
        size_t len = strlen(line);
        if (len > 0 && line[len - 1] == '\n')
            line[len - 1] = '\0';

        if (!process(line))
            break;
    }
    return 0;
}
