/*
 * BRICK-64 / C64-DOS Simulator
 * DOS-style CLI for a LEGO Commodore 64
 * with C64-DOS + C64-NET + USB support.
 *
 * Builds on Linux and macOS (Apple Silicon & Intel).
 *
 * Build:  make
 * Run:    ./c64dos
 * Demo:   ./c64dos --demo
 */

#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <unistd.h>
#include <time.h>

#define VERSION     "1.1"
#define FREE_BLOCKS 202
#define USB_FREE    3840
#define DISK_NAME   "BRICK-64"
#define USB_NAME    "USB-STICK"
#define MAX_LINE    256
#define MAX_PROMPT  8

typedef struct {
    const char *name;
    const char *type;
    int blocks;
    const char *content;
} FileEntry;

static FileEntry disk[] = {
    { "BRICK-64",   "DEL",  0, NULL },
    { "HELLO.PRG",  "PRG", 12, NULL },
    { "README.SEQ", "SEQ", 34,
      "BRICK-64 / C64-DOS\n"
      "==================\n\n"
      "Welcome to the LEGO-style Commodore 64 experience.\n"
      "Type HELP for available commands.\n" },
};
static const int disk_count = sizeof(disk) / sizeof(disk[0]);

static FileEntry usb_disk[] = {
    { "USB-STICK",  "DEL",  0, NULL },
    { "GAMES.PRG",  "PRG", 45, NULL },
    { "NOTES.SEQ",  "SEQ",  8,
      "Notes from the future.\n"
      "This file lives on a simulated USB stick (device 10).\n" },
    { "PHOTO.KOA",  "PRG", 32, NULL },
};
static const int usb_count = sizeof(usb_disk) / sizeof(usb_disk[0]);

static const char *NET_IP  = "192.168.64.64";
static const char *NET_GW  = "192.168.64.1";
static const char *NET_DNS = "8.8.8.8";

static char mode[16] = "CLASSIC";

static const char *banner =
    "\n"
    "┌──────────────────────────────────────┐\n"
    "│ BRICK-64  C64-DOS " VERSION "                │\n"
    "│ 64K RAM   DRIVE 8 READY              │\n"
    "│ NET READY   USB READY                │\n"
    "└──────────────────────────────────────┘\n";

static const char *help_text =
    "\n"
    "Core commands:\n"
    "  DIR [8|10]          List directory (8=floppy, 10=USB)\n"
    "  LOAD\"NAME\",8,1      Load from floppy\n"
    "  LOAD\"NAME\",10,1     Load from USB\n"
    "  SAVE\"NAME\",8        Save to floppy\n"
    "  TYPE\"NAME\",8|10     Print sequential file\n"
    "  STATUS [USB|NET]    Device / network status\n"
    "  INFO LIMITS         Memory & file limits\n"
    "  MODE [CLASSIC|HIRES|USB]   Display mode\n"
    "  HELP                This help\n"
    "  BASIC / RESET / EXIT\n"
    "\n"
    "Network (C64-NET cartridge):\n"
    "  IFCONFIG            Show IP configuration\n"
    "  PING <host>         ICMP echo\n"
    "  NETSTAT             Open connections\n"
    "  HTTPGET <url>       Simple HTTP fetch (demo)\n"
    "  NET                 Switch to NET:\\> prompt\n";

static const char *limits_text =
    "\n"
    "PRG MAX: ~202 BLOCKS\n"
    "SEQ MAX: 168656 BYTES\n"
    "REL MAX: 167132 BYTES/DISK\n"
    "BASIC RAM: $0801-$9FFF\n"
    "USB CAPACITY: ~1.9 MB (simulated)\n";

static void to_upper(char *s) {
    for (; *s; s++) *s = (char)toupper((unsigned char)*s);
}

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
    size_t i = 0;
    while (*p && *p != ',' && !isspace((unsigned char)*p) && i < outsz - 1)
        out[i++] = *p++;
    out[i] = '\0';
    return i > 0;
}

static int parse_device(const char *arg) {
    if (strstr(arg, ",10") || strstr(arg, " 10")) return 10;
    return 8;
}

static FileEntry *find_file(FileEntry *store, int count, const char *name) {
    for (int i = 0; i < count; i++) {
        if (strcasecmp(store[i].name, name) == 0)
            return &store[i];
    }
    return NULL;
}

static void msleep(int ms) {
    usleep(ms * 1000);
}

static void cmd_dir(int device) {
    FileEntry *store;
    int count, freeb;
    const char *vol;

    if (device == 10) {
        store = usb_disk; count = usb_count; freeb = USB_FREE; vol = USB_NAME;
        printf("\nDEVICE 10 (USB)\n");
    } else {
        store = disk; count = disk_count; freeb = FREE_BLOCKS; vol = DISK_NAME;
        printf("\n");
    }

    printf("0 \"%-16s\" 64 2A\n", vol);
    for (int i = 0; i < count; i++) {
        if (strcmp(store[i].name, vol) == 0) continue;
        printf("%2d \"%-16s\" %s  %d\n",
               store[i].blocks, store[i].name, store[i].type, store[i].blocks);
    }
    printf("%d BLOCKS FREE\n\n", freeb);
}

static void cmd_load(const char *name, int device) {
    FileEntry *store = (device == 10) ? usb_disk : disk;
    int count = (device == 10) ? usb_count : disk_count;
    FileEntry *f = find_file(store, count, name);
    if (!f || strcmp(f->type, "PRG") != 0) {
        printf("?FILE NOT FOUND  ERROR\n");
        return;
    }
    printf("LOADING\n");
    msleep(350);
    printf("READY.\n");
}

static void cmd_type(const char *name, int device) {
    FileEntry *store = (device == 10) ? usb_disk : disk;
    int count = (device == 10) ? usb_count : disk_count;
    FileEntry *f = find_file(store, count, name);
    if (!f || strcmp(f->type, "SEQ") != 0) {
        printf("?FILE NOT FOUND  ERROR\n");
        return;
    }
    printf("\n%s\n", f->content ? f->content : "(empty)");
}

static void cmd_status(const char *what) {
    if (strcasecmp(what, "USB") == 0) {
        printf("USB DEVICE 10\n");
        printf("  VOLUME: %s\n", USB_NAME);
        printf("  FREE:   %d BLOCKS\n", USB_FREE);
        printf("  STATE:  READY\n");
    } else if (strcasecmp(what, "NET") == 0) {
        printf("C64-NET CARTRIDGE\n");
        printf("  IP:     %s\n", NET_IP);
        printf("  GW:     %s\n", NET_GW);
        printf("  DNS:    %s\n", NET_DNS);
        printf("  LINK:   UP\n");
    } else {
        printf("0,%s,00,00\n", DISK_NAME);
        printf("%d BLOCKS FREE.\n", FREE_BLOCKS);
        printf("MODE: %s\n", mode);
    }
}

static void cmd_mode(const char *arg) {
    char buf[32];
    strncpy(buf, arg, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    to_upper(buf);

    if (buf[0] == '\0') {
        printf("CURRENT MODE: %s\n", mode);
        if (strcmp(mode, "CLASSIC") == 0)
            printf("  40x25 text (green phosphor)\n");
        else if (strcmp(mode, "HIRES") == 0)
            printf("  320x200 multicolor\n");
        else
            printf("  800x600 via USB display adapter\n");
        printf("Available: CLASSIC  HIRES  USB\n");
        return;
    }

    if (strcmp(buf, "CLASSIC") == 0 || strcmp(buf, "HIRES") == 0 ||
        strcmp(buf, "USB") == 0) {
        strncpy(mode, buf, sizeof(mode) - 1);
        printf("MODE SET TO %s\n", mode);
        if (strcmp(mode, "USB") == 0)
            printf("USB DISPLAY ADAPTER ACTIVE\n");
    } else {
        printf("?UNKNOWN MODE  (CLASSIC|HIRES|USB)\n");
    }
}

static void cmd_ifconfig(void) {
    printf("\n");
    printf("C64-NET0: flags=UP,BROADCAST\n");
    printf("  inet %s  netmask 255.255.255.0\n", NET_IP);
    printf("  gateway %s\n", NET_GW);
    printf("  dns %s\n", NET_DNS);
    printf("  ether 64:64:64:01:02:03\n\n");
}

static void cmd_ping(const char *host) {
    if (!host || !host[0]) {
        printf("?SYNTAX ERROR  (PING <host>)\n");
        return;
    }
    printf("PING %s (%s): 56 data bytes\n", host, host);
    srand((unsigned)time(NULL));
    for (int i = 1; i <= 4; i++) {
        msleep(250);
        int ms = 12 + (rand() % 37);
        printf("64 bytes from %s: icmp_seq=%d time=%d ms\n", host, i, ms);
    }
    printf("--- ping statistics ---\n");
    printf("4 packets transmitted, 4 received, 0%% packet loss\n");
}

static void cmd_netstat(void) {
    printf("\nActive connections\n");
    printf("Proto  Local Address          Foreign Address        State\n");
    printf("tcp    %s:64            0.0.0.0:*              LISTEN\n", NET_IP);
    printf("udp    %s:53            %s:53           ESTABLISHED\n\n", NET_IP, NET_DNS);
}

static void cmd_httpget(const char *url) {
    if (!url || !url[0]) {
        printf("?SYNTAX ERROR  (HTTPGET <url>)\n");
        return;
    }
    printf("GET %s\n", url);
    msleep(400);
    printf("HTTP/1.1 200 OK\n");
    printf("Content-Type: text/plain\n\n");
    printf("BRICK-64 says hello from the network.\n");
    printf("(demo response – no real sockets used)\n\n");
}

static int process(const char *line, char *prompt) {
    char buf[MAX_LINE];
    strncpy(buf, line, MAX_LINE - 1);
    buf[MAX_LINE - 1] = '\0';

    char *p = buf;
    while (*p && isspace((unsigned char)*p)) p++;
    if (*p == 0) return 1;

    char upper[MAX_LINE];
    strncpy(upper, p, MAX_LINE - 1);
    upper[MAX_LINE - 1] = '\0';
    to_upper(upper);

    /* Isolate command token (letters only at start) */
    char cmd[32];
    size_t ci = 0;
    while (upper[ci] && isalpha((unsigned char)upper[ci]) && ci < sizeof(cmd) - 1) {
        cmd[ci] = upper[ci];
        ci++;
    }
    cmd[ci] = '\0';

    char *rest = upper + ci;
    while (*rest && (isspace((unsigned char)*rest) || *rest == '"' )) {
        /* keep the quote for LOAD/TYPE parsers – only skip spaces */
        if (*rest == '"') break;
        rest++;
    }
    /* For commands that take a free-form argument, rest points at the remainder */

    if (strcmp(cmd, "EXIT") == 0 || strcmp(cmd, "QUIT") == 0 ||
        strcmp(cmd, "BYE") == 0) {
        printf("READY.\n");
        return 0;
    }

    if (strcmp(cmd, "RESET") == 0) {
        printf("\n*** BRICK-64 REBOOT ***\n\n");
        msleep(300);
        printf("%s", banner);
        strcpy(prompt, "C64");
        return 1;
    }

    if (strcmp(cmd, "BASIC") == 0) {
        printf("\n***** COMMODORE 64 BASIC V2 *****\n\n");
        printf(" 64K RAM SYSTEM  38911 BASIC BYTES FREE\n\n");
        printf("READY.\n");
        printf("(Returning to C64-DOS shell...)\n\n");
        strcpy(prompt, "C64");
        return 1;
    }

    if (strcmp(cmd, "NET") == 0) {
        printf("C64-NET SHELL\n");
        strcpy(prompt, "NET");
        return 1;
    }

    if (strcmp(cmd, "DIR") == 0) {
        int dev = (rest && strstr(rest, "10")) ? 10 : 8;
        cmd_dir(dev);
        return 1;
    }

    if (strcmp(cmd, "LOAD") == 0) {
        char name[64];
        if (extract_name(p + 4, name, sizeof(name)))
            cmd_load(name, parse_device(p + 4));
        else
            printf("?SYNTAX ERROR\n");
        return 1;
    }

    if (strcmp(cmd, "TYPE") == 0) {
        char name[64];
        if (extract_name(p + 4, name, sizeof(name)))
            cmd_type(name, parse_device(p + 4));
        else
            printf("?SYNTAX ERROR\n");
        return 1;
    }

    if (strcmp(cmd, "STATUS") == 0) {
        cmd_status(rest);
        return 1;
    }

    if (strcmp(cmd, "MODE") == 0) {
        cmd_mode(rest);
        return 1;
    }

    if (strcmp(cmd, "IFCONFIG") == 0 || strcmp(cmd, "IP") == 0) {
        cmd_ifconfig();
        return 1;
    }

    if (strcmp(cmd, "PING") == 0) {
        cmd_ping(rest);
        return 1;
    }

    if (strcmp(cmd, "NETSTAT") == 0) {
        cmd_netstat();
        return 1;
    }

    if (strcmp(cmd, "HTTPGET") == 0) {
        cmd_httpget(rest);
        return 1;
    }

    if (strcmp(cmd, "INFO") == 0 || strcmp(cmd, "LIMITS") == 0) {
        printf("%s", limits_text);
        return 1;
    }

    if (strcmp(cmd, "HELP") == 0 || strcmp(upper, "?") == 0) {
        printf("%s", help_text);
        return 1;
    }

    if (strcmp(cmd, "SAVE") == 0 || strcmp(cmd, "SCRATCH") == 0 ||
        strcmp(cmd, "RENAME") == 0 || strcmp(cmd, "COPY") == 0 ||
        strcmp(cmd, "HEADER") == 0) {
        printf("(Command recognized – simulated only)\n");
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
        "DIR 10",
        "LOAD\"HELLO.PRG\",8,1",
        "LOAD\"GAMES.PRG\",10,1",
        "STATUS",
        "STATUS USB",
        "STATUS NET",
        "MODE",
        "MODE HIRES",
        "MODE USB",
        "IFCONFIG",
        "PING 8.8.8.8",
        "NETSTAT",
        "HTTPGET http://brick64.local/",
        "INFO LIMITS",
        "HELP",
        NULL
    };
    char prompt[MAX_PROMPT] = "C64";
    for (int i = 0; commands[i]; i++) {
        printf("%s:\\> %s\n", prompt, commands[i]);
        process(commands[i], prompt);
        msleep(450);
    }
    printf("%s:\\> _\n", prompt);
    printf("\n(Demo complete. Run without --demo for interactive mode.)\n");
}

int main(int argc, char *argv[]) {
    if (argc > 1 && (strcmp(argv[1], "--demo") == 0 || strcmp(argv[1], "-d") == 0)) {
        run_demo();
        return 0;
    }

    printf("%s", banner);
    printf("Type HELP for commands, EXIT to quit.\n\n");

    char prompt[MAX_PROMPT] = "C64";
    char line[MAX_LINE];

    while (1) {
        printf("%s:\\> ", prompt);
        fflush(stdout);
        if (!fgets(line, sizeof(line), stdin)) {
            printf("\nREADY.\n");
            break;
        }
        size_t len = strlen(line);
        if (len > 0 && line[len - 1] == '\n')
            line[len - 1] = '\0';

        if (!process(line, prompt))
            break;
    }
    return 0;
}
