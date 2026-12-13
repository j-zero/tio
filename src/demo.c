/*
 * tio - a serial device I/O tool
 *
 * The demo board: a simulated device on a pseudo terminal, for trying tio
 * without hardware. It boots like a small embedded board (U-Boot, Linux) and
 * then offers a shell with commands that exercise the features of tio. It
 * talks 115200 8N1; with other port settings its text arrives garbled, as it
 * would from real hardware.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include "options.h"
#include "demo.h"

#define PROMPT_SHELL "\x1b[1;32mroot@demo\x1b[0m:\x1b[1;34m~\x1b[0m# "
#define PROMPT_UBOOT "=> "

typedef enum
{
    STATE_OFF,
    STATE_UBOOT,
    STATE_SHELL,
} state_t;

static int master_fd = -1;
static int slave_fd = -1;
static char slave_name[128];
static pthread_t thread;
static volatile bool connect_pending = false;

static struct
{
    state_t state;
    char line[256];
    size_t length;
    char previous;
    int escape;           /* Bytes of an escape sequence still to swallow */
    bool stream;
    bool lf_only;
    bool led;
    double booted;        /* Monotonic seconds at boot */
    double next_reading;
} board;

/*************************************************************************/
/* Time                                                                  */
/*************************************************************************/

static double now(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void sleep_ms(int ms)
{
    usleep(ms * 1000);
}

/*************************************************************************/
/* Output                                                                */
/*************************************************************************/

/* Whether tio listens with the settings of the board. */
static bool settings_match(void)
{
    return option.baudrate == 115200 && option.databits == 8 &&
           option.parity == PARITY_NONE && option.stopbits == 1;
}

static void write_all(const char *data, size_t count)
{
    while (count > 0)
    {
        ssize_t written = write(master_fd, data, count);
        if (written < 0)
        {
            if (errno == EINTR || errno == EAGAIN)
            {
                sleep_ms(5);
                continue;
            }
            return;
        }
        data += written;
        count -= written;
    }
}

/* Sends bytes as they arrive at the other end: garbled if the settings of
 * tio do not match those of the board. */
static void send_raw(const char *data, size_t count)
{
    static unsigned int noise = 12345;
    char garbled[512];

    if (settings_match())
    {
        write_all(data, count);
        return;
    }

    while (count > 0)
    {
        size_t chunk = count < sizeof(garbled) ? count : sizeof(garbled);
        for (size_t i = 0; i < chunk; i++)
        {
            noise = noise * 1103515245 + 12345;
            unsigned char c = data[i] ^ (noise >> 16);
            /* Mostly bytes with the high bit set, some control characters
             * and letters, as from a wrong baud rate. */
            garbled[i] = (noise >> 24) % 5 ? (c | 0x80) : (c & 0x7f);
            if (garbled[i] == 0x1b)
            {
                garbled[i] = 0xfe;
            }
        }
        write_all(garbled, chunk);
        data += chunk;
        count -= chunk;
    }
}

/* Sends text; "\n" becomes the line ending of the board. */
static void send(const char *text)
{
    const char *newline;

    while ((newline = strchr(text, '\n')) != NULL)
    {
        send_raw(text, newline - text);
        if (board.lf_only)
        {
            send_raw("\n", 1);
        }
        else
        {
            send_raw("\r\n", 2);
        }
        text = newline + 1;
    }
    send_raw(text, strlen(text));
}

static void sendf(const char *format, ...) __attribute__((format(printf, 1, 2)));

static void sendf(const char *format, ...)
{
    va_list args;
    char *text;

    va_start(args, format);
    if (vasprintf(&text, format, args) >= 0)
    {
        send(text);
        free(text);
    }
    va_end(args);
}

static void prompt(void)
{
    if (board.state == STATE_UBOOT)
    {
        send(PROMPT_UBOOT);
    }
    else
    {
        if (board.led)
        {
            send("\x1b[33m*\x1b[0m ");
        }
        send(PROMPT_SHELL);
    }
}

/*************************************************************************/
/* Input                                                                 */
/*************************************************************************/

/* Waits up to `ms` for input from tio. */
static ssize_t receive(char *buffer, size_t size, int ms)
{
    fd_set fds;
    struct timeval tv = { ms / 1000, (ms % 1000) * 1000 };
    ssize_t count;

    FD_ZERO(&fds);
    FD_SET(master_fd, &fds);
    if (select(master_fd + 1, &fds, NULL, NULL, &tv) <= 0)
    {
        return 0;
    }
    count = read(master_fd, buffer, size);
    if (count < 0)
    {
        /* EIO while nobody has the other end open */
        sleep_ms(50);
        return 0;
    }
    return count;
}

/*************************************************************************/
/* Boot                                                                  */
/*************************************************************************/

static const char *kernel_log[] =
{
    "Booting Linux on physical CPU 0x0",
    "Linux version 6.6.63-demo (builder@tio) (arm-linux-gcc 13.3.0) #1 SMP PREEMPT",
    "CPU: ARMv7 Processor [410fc075] revision 5 (ARMv7), cr=10c5387d",
    "OF: fdt: Machine model: tio demo board",
    "Memory: 497652K/524288K available",
    "rcu: Preemptible hierarchical RCU implementation.",
    "clocksource: arch_sys_counter: mask: 0xffffffffffffff max_cycles: 0x588fe9dc0",
    "Console: colour dummy device 80x30",
    "printk: console [ttyS0] enabled",
    "Serial: 8250/16550 driver, 4 ports, IRQ sharing disabled",
    "mmc0: new high speed SDHC card at address aaaa",
    "mmcblk0: mmc0:aaaa SC16G 14.8 GiB",
    " mmcblk0: p1 p2",
    "usbcore: registered new interface driver usb-storage",
    "i2c_dev: i2c /dev entries driver",
    "sensor 1-0040: temperature and humidity sensor found",
    "EXT4-fs (mmcblk0p2): mounted filesystem with ordered data mode.",
    "VFS: Mounted root (ext4 filesystem) on device 179:2.",
    "Freeing unused kernel memory: 1024K",
    "Run /sbin/init as init process",
};

static void print_kernel_log(void)
{
    for (size_t i = 0; i < sizeof(kernel_log) / sizeof(kernel_log[0]); i++)
    {
        long stamp = i == 0 ? 0 : 50000 + i * 137000L + (i > 9 ? 800000 : 0);
        sendf("[%5ld.%06ld] %s\n", stamp / 1000000, stamp % 1000000, kernel_log[i]);
    }
}

static void boot_linux(void)
{
    send("\nStarting kernel ...\n\n");
    sleep_ms(400);
    for (size_t i = 0; i < sizeof(kernel_log) / sizeof(kernel_log[0]); i++)
    {
        long stamp = i == 0 ? 0 : 50000 + i * 137000L + (i > 9 ? 800000 : 0);
        sendf("[%5ld.%06ld] %s\n", stamp / 1000000, stamp % 1000000, kernel_log[i]);
        sleep_ms(40 + (i % 4) * 30);
    }
    sleep_ms(200);
    send("Starting syslogd: OK\nStarting klogd: OK\nStarting network: OK\n\n");
    sleep_ms(300);
    send("Welcome to the tio demo board\n");
    send("demo login: root (automatic login)\n\n");
    send("Type \x1b[1mhelp\x1b[0m for the commands of this board.\n\n");
    board.state = STATE_SHELL;
    board.booted = now();
    prompt();
}

/* U-Boot, with a countdown that a key interrupts. */
static void boot(void)
{
    char buffer[64];

    memset(&board, 0, sizeof(board));
    board.booted = now();

    sleep_ms(300);
    send("\n\nU-Boot SPL 2024.01 (Dec 01 2026 - 12:00:00 +0000)\n");
    send("DRAM: 512 MiB\nTrying to boot from MMC1\n\n");
    sleep_ms(250);
    send("U-Boot 2024.01 (Dec 01 2026 - 12:00:00 +0000) tio demo board\n\n");
    send("CPU:   ARM Cortex-A7 @ 1.2 GHz\nModel: tio demo board\nDRAM:  512 MiB\n");
    send("MMC:   mmc@1c0f000: 0\nIn:    serial\nOut:   serial\nErr:   serial\n");
    send("Net:   eth0: ethernet@1c30000\n");
    send("Hit any key to stop autoboot:  3");

    for (int second = 2; second >= 0; second--)
    {
        double until = now() + 1.0;
        while (now() < until)
        {
            if (receive(buffer, sizeof(buffer), 50) > 0)
            {
                send("\b\b\b 0 \n");
                board.state = STATE_UBOOT;
                prompt();
                return;
            }
        }
        sendf("\b\b\b%2d ", second);
    }
    send("\n");
    boot_linux();
}

/*************************************************************************/
/* Commands                                                              */
/*************************************************************************/

static double temperature(void)
{
    double t = now() - board.booted;
    return 23.0 + 2.0 * sin(t / 20.0) + (rand() % 100) / 250.0;
}

static double humidity(void)
{
    double t = now() - board.booted;
    return 45.0 + 5.0 * cos(t / 33.0) + (rand() % 100) / 100.0;
}

static void reading(void)
{
    double t = now() - board.booted;
    sendf("[%5d.%03d] sensor: temp=%.2f C humidity=%.1f %%\n",
          (int) t, (int) ((t - (int) t) * 1000), temperature(), humidity());
}

/* Returns whether a prompt follows. */
static bool shell_command(char *line)
{
    char *saveptr = NULL;
    char *command = strtok_r(line, " \t", &saveptr);
    char *argument = strtok_r(NULL, "", &saveptr);

    if (command == NULL)
    {
        return true;
    }

    if (strcmp(command, "help") == 0)
    {
        send("Commands of the tio demo board:\n"
             "  help              this list\n"
             "  uname [-a]        the system\n"
             "  uptime            time since boot\n"
             "  ls, cat <file>    files: motd, config.txt\n"
             "  echo <text>       print text\n"
             "  led on|off        the LED (a * in front of the prompt)\n"
             "  temp              one sensor reading\n"
             "  stream [on|off]   a reading every second (Ctrl+C stops it)\n"
             "  hex               all 256 byte values (try output mode hex)\n"
             "  lf, crlf          line endings LF or CR LF (try mapping INLCRNL)\n"
             "  colors            ANSI colours (try --log-strip)\n"
             "  bell              ring the bell (try --alert)\n"
             "  dmesg             the kernel messages\n"
             "  clear             clear the screen\n"
             "  reboot            restart the board\n"
             "The board talks 115200 8N1: other settings in the menu of tio\n"
             "(ctrl-t space) garble its text, as with real hardware.\n");
    }
    else if (strcmp(command, "uname") == 0)
    {
        if (argument && strcmp(argument, "-a") == 0)
        {
            send("Linux demo 6.6.63-demo #1 SMP PREEMPT armv7l GNU/Linux\n");
        }
        else
        {
            send("Linux\n");
        }
    }
    else if (strcmp(command, "uptime") == 0)
    {
        int seconds = (int) (now() - board.booted);
        sendf(" up %d min %d s,  load average: 0.%02d, 0.%02d, 0.%02d\n",
              seconds / 60, seconds % 60, rand() % 40, rand() % 30, rand() % 20);
    }
    else if (strcmp(command, "ls") == 0)
    {
        send("\x1b[1;34mbin\x1b[0m  config.txt  motd  \x1b[1;34mtmp\x1b[0m\n");
    }
    else if (strcmp(command, "cat") == 0)
    {
        if (argument && strcmp(argument, "motd") == 0)
        {
            send("Hello from the tio demo board. Nothing here is real.\n");
        }
        else if (argument && strcmp(argument, "config.txt") == 0)
        {
            send("baudrate=115200\ndatabits=8\nparity=none\nstopbits=1\n");
        }
        else
        {
            sendf("cat: %s: No such file or directory\n", argument ? argument : "");
        }
    }
    else if (strcmp(command, "echo") == 0)
    {
        sendf("%s\n", argument ? argument : "");
    }
    else if (strcmp(command, "led") == 0)
    {
        if (argument && strcmp(argument, "on") == 0)
        {
            board.led = true;
        }
        else if (argument && strcmp(argument, "off") == 0)
        {
            board.led = false;
        }
        else
        {
            sendf("LED is %s\n", board.led ? "on" : "off");
        }
    }
    else if (strcmp(command, "temp") == 0)
    {
        sendf("%.2f C\n", temperature());
    }
    else if (strcmp(command, "stream") == 0)
    {
        board.stream = !(argument && strcmp(argument, "off") == 0);
        board.next_reading = now() + 1.0;
        sendf("Streaming readings %s\n", board.stream ? "every second, Ctrl+C stops" : "stopped");
    }
    else if (strcmp(command, "hex") == 0)
    {
        char bytes[256];
        for (int i = 0; i < 256; i++)
        {
            bytes[i] = (char) i;
        }
        send_raw(bytes, sizeof(bytes));
        send("\n");
    }
    else if (strcmp(command, "lf") == 0)
    {
        board.lf_only = true;
        send("Line endings are LF now.\n");
    }
    else if (strcmp(command, "crlf") == 0)
    {
        board.lf_only = false;
        send("Line endings are CR LF now.\n");
    }
    else if (strcmp(command, "colors") == 0 || strcmp(command, "colours") == 0)
    {
        for (int i = 30; i <= 37; i++)
        {
            sendf("\x1b[%dm colour %d \x1b[0m", i, i);
        }
        send("\n");
        for (int i = 40; i <= 47; i++)
        {
            sendf("\x1b[%d;30m colour %d \x1b[0m", i, i);
        }
        send("\n\x1b[1mbold\x1b[0m \x1b[4munderlined\x1b[0m \x1b[7mreversed\x1b[0m\n");
    }
    else if (strcmp(command, "bell") == 0)
    {
        send("\a");
    }
    else if (strcmp(command, "dmesg") == 0)
    {
        print_kernel_log();
    }
    else if (strcmp(command, "clear") == 0)
    {
        send("\x1b[H\x1b[2J");
    }
    else if (strcmp(command, "reboot") == 0)
    {
        send("reboot: Restarting system\n");
        sleep_ms(500);
        boot();
        return false;
    }
    else
    {
        sendf("-sh: %s: not found\n", command);
    }
    return true;
}

static bool uboot_command(char *line)
{
    char *saveptr = NULL;
    char *command = strtok_r(line, " \t", &saveptr);

    if (command == NULL)
    {
        return true;
    }
    if (strcmp(command, "help") == 0)
    {
        send("boot      - boot Linux\n"
             "help      - print command description/usage\n"
             "printenv  - print environment variables\n"
             "reset     - Perform RESET of the CPU\n"
             "version   - print monitor, compiler and linker version\n");
    }
    else if (strcmp(command, "printenv") == 0)
    {
        send("baudrate=115200\nbootcmd=run distro_bootcmd\nbootdelay=3\n"
             "console=ttyS0,115200\nstdin=serial\nstdout=serial\n\n"
             "Environment size: 112/131068 bytes\n");
    }
    else if (strcmp(command, "version") == 0)
    {
        send("U-Boot 2024.01 (Dec 01 2026 - 12:00:00 +0000) tio demo board\n");
    }
    else if (strcmp(command, "boot") == 0)
    {
        boot_linux();
        return false;
    }
    else if (strcmp(command, "reset") == 0)
    {
        send("resetting ...\n");
        boot();
        return false;
    }
    else
    {
        sendf("Unknown command '%s' - try 'help'\n", command);
    }
    return true;
}

/* One byte from tio. */
static void handle(char c)
{
    if (board.state == STATE_OFF)
    {
        return;
    }

    /* With other settings the board hears garbage, and echoes it. */
    if (!settings_match())
    {
        send_raw(&c, 1);
        return;
    }

    if (board.escape > 0)
    {
        /* Arrow keys and the like: ESC [ x */
        board.escape--;
        if (board.escape == 0 && c >= '0' && c <= '9')
        {
            board.escape = 1;
        }
        return;
    }

    switch (c)
    {
        case 0x1b:
            board.escape = 2;
            break;

        case 0x03: /* Ctrl+C */
            send("^C\n");
            board.stream = false;
            board.length = 0;
            prompt();
            break;

        case 0x0c: /* Ctrl+L */
            send("\x1b[H\x1b[2J");
            prompt();
            send_raw(board.line, board.length);
            break;

        case '\n':
            if (board.previous == '\r')
            {
                break;
            }
            /* fall through */
        case '\r':
        {
            char line[sizeof(board.line)];
            state_t state = board.state;

            memcpy(line, board.line, board.length);
            line[board.length] = 0;
            board.length = 0;
            send("\n");
            if (state == STATE_UBOOT ? uboot_command(line) : shell_command(line))
            {
                prompt();
            }
            break;
        }

        case 0x7f:
        case 0x08:
            if (board.length > 0)
            {
                board.length--;
                send("\b \b");
            }
            break;

        default:
            if ((unsigned char) c >= 0x20 && board.length < sizeof(board.line) - 1)
            {
                board.line[board.length++] = c;
                send_raw(&c, 1);
            }
            break;
    }
    board.previous = c;
}

/*************************************************************************/
/* Thread                                                                */
/*************************************************************************/

static void *demo_thread(void *arg)
{
    char buffer[256];

    (void) arg;

    while (true)
    {
        if (connect_pending)
        {
            connect_pending = false;
            boot();
        }

        ssize_t count = receive(buffer, sizeof(buffer), 100);
        for (ssize_t i = 0; i < count; i++)
        {
            handle(buffer[i]);
        }

        if (board.state == STATE_SHELL && board.stream && now() >= board.next_reading)
        {
            reading();
            board.next_reading += 1.0;
        }
    }
    return NULL;
}

const char *demo_start(void)
{
    struct termios raw;

    master_fd = posix_openpt(O_RDWR | O_NOCTTY);
    if (master_fd < 0 || grantpt(master_fd) != 0 || unlockpt(master_fd) != 0 ||
        ptsname_r(master_fd, slave_name, sizeof(slave_name)) != 0)
    {
        fprintf(stderr, "Error: Could not create the demo device (%s)\n", strerror(errno));
        exit(EXIT_FAILURE);
    }

    /* Held open, so the board does not read EIO between connections, and
     * raw until tio configures it. */
    slave_fd = open(slave_name, O_RDWR | O_NOCTTY);
    if (slave_fd >= 0 && tcgetattr(slave_fd, &raw) == 0)
    {
        cfmakeraw(&raw);
        tcsetattr(slave_fd, TCSANOW, &raw);
    }

    srand(time(NULL));

    if (pthread_create(&thread, NULL, demo_thread, NULL) != 0)
    {
        fprintf(stderr, "Error: Could not start the demo device\n");
        exit(EXIT_FAILURE);
    }
    pthread_detach(thread);

    return slave_name;
}

void demo_connected(void)
{
    connect_pending = true;
}
