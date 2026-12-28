
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/ip_icmp.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include <errno.h>

/* Symbiote Chat Client
 * Protocol: SYM1/ICMP
 * Version : 0.4.0
 */

#define SYM_BODY       256
#define SYM_TEXT       224
#define SYM_HEADER     8
#define SYM_INTERVAL   1000
#define SYM_NICK_LEN   8
#define SYM_MAGIC      "SYM1"

#define SYM_KIND       1
#define SYM_REQUEST    1
#define SYM_RESPONSE   2

#define SYM_FLAG_ACK   0x02

struct sym_client {
    int socket;

    struct sockaddr_in target;

    uint8_t channel;

    uint16_t sequence;
    uint16_t first_sequence;
    uint16_t post_id;

    uint32_t boot;
    uint32_t last;

    char nickname[SYM_NICK_LEN];

    char input[1024];
    size_t input_length;
    int input_eof;

    char message[SYM_TEXT];
    size_t message_length;

    int64_t next_send;
};

/* ---------------------------------------------------------
 * Protocol primitives
 * --------------------------------------------------------- */

static void put16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}

static void put32(uint8_t *p, uint32_t value)
{
    put16(p, (uint16_t)(value >> 16));
    put16(p + 2, (uint16_t)value);
}

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t get32(const uint8_t *p)
{
    return ((uint32_t)get16(p) << 16) | get16(p + 2);
}

static int clean(int c)
{
    return (c >= 0x20 && c <= 0x7E) ? c : '?';
}

static int64_t now_ms(void)
{
    struct timespec t;

    if (clock_gettime(CLOCK_MONOTONIC, &t) < 0)
        return 0;

    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* ---------------------------------------------------------
 * Packet construction
 * --------------------------------------------------------- */

static void build_packet(
    const struct sym_client *client,
    uint8_t packet[SYM_HEADER + SYM_BODY])
{
    uint8_t *body = packet + SYM_HEADER;

    memset(packet, 0, SYM_HEADER + SYM_BODY);

    packet[0] = ICMP_ECHO;

    put16(packet + 6, (uint16_t)(client->sequence + 1));

    memcpy(body, SYM_MAGIC, 4);

    body[4] = SYM_KIND;
    body[5] = SYM_REQUEST;
    body[7] = client->channel;

    put32(body + 8, client->boot);
    put32(body + 12, client->last);

    put16(body + 20, client->post_id);
    put16(body + 22, (uint16_t)client->message_length);

    memcpy(body + 24, client->nickname, SYM_NICK_LEN);

    memcpy(body + 32, client->message, client->message_length);
}

/* ---------------------------------------------------------
 * Packet validation
 * --------------------------------------------------------- */

static int valid_packet(
    const struct sym_client *client,
    const uint8_t *packet,
    ssize_t length)
{
    if (length != SYM_HEADER + SYM_BODY)
        return 0;

    const uint8_t *body = packet + SYM_HEADER;

    return packet[0] == ICMP_ECHOREPLY
        && memcmp(body, SYM_MAGIC, 4) == 0
        && body[4] == SYM_KIND
        && body[5] == SYM_RESPONSE
        && body[7] == client->channel;
}

/* ---------------------------------------------------------
 * Input processing
 * --------------------------------------------------------- */

static void consume_input(struct sym_client *client)
{
    while (!client->message_length && client->input_length) {

        char *newline = memchr(
            client->input,
            '\n',
            client->input_length
        );

        if (!newline && !client->input_eof
            && client->input_length < SYM_TEXT)
            break;

        size_t length = newline
            ? (size_t)(newline - client->input)
            : client->input_length;

        size_t consumed = newline ? length + 1 : length;

        if (length > SYM_TEXT) {
            length = SYM_TEXT;
            consumed = SYM_TEXT;
        }

        for (size_t i = 0; i < length; i++)
            client->message[i] =
                (char)clean((unsigned char)client->input[i]);

        client->message_length = length;

        memmove(
            client->input,
            client->input + consumed,
            client->input_length - consumed
        );

        client->input_length -= consumed;

        if (length) {
            client->post_id++;
            client->first_sequence =
                (uint16_t)(client->sequence + 1);

            client->next_send = 0;
        }
    }
}

static void read_input(struct sym_client *client)
{
    char buffer[SYM_TEXT];

    ssize_t length = read(STDIN_FILENO, buffer, sizeof(buffer));

    if (length < 0) {
        if (errno == EINTR)
            return;

        perror("read");
        client->input_eof = 1;
        return;
    }

    if (length == 0) {
        client->input_eof = 1;
        return;
    }

    size_t available = sizeof(client->input) - client->input_length;
    size_t count = (size_t)length;

    if (count > available)
        count = available;

    memcpy(
        client->input + client->input_length,
        buffer,
        count
    );

    client->input_length += count;
}
/* ---------------------------------------------------------
 * Transmission
 * --------------------------------------------------------- */

static void transmit(struct sym_client *client)
{
    uint8_t packet[SYM_HEADER + SYM_BODY];

    client->sequence++;

    build_packet(client, packet);

    if (send(client->socket, packet, sizeof(packet), 0) < 0)
        perror("send");

    client->next_send = now_ms() + SYM_INTERVAL;
}

/* ---------------------------------------------------------
 * Response processing
 * --------------------------------------------------------- */

static void process_response(
    struct sym_client *client,
    const uint8_t *packet)
{
    const uint8_t *body = packet + SYM_HEADER;

    uint16_t response_sequence = get16(packet + 6);

    /* Acknowledgement of our pending post. */

    if (client->message_length &&
        (int16_t)(response_sequence - client->first_sequence) >= 0) {

        client->message_length = 0;
        client->next_send = 0;
    }

    /* Server boot/session tracking. */

    uint32_t boot = get32(body + 8);

    if (boot != client->boot) {
        client->boot = boot;
        client->last = 0;

        puts("*** Server accepted");
    }

    /* Incoming message tracking. */

    uint32_t number = get32(body + 12);
    uint32_t length = get16(body + 22);

    if (!length || length > SYM_TEXT || number <= client->last)
        return;

    if (client->last && number > client->last + 1)
        puts("*** Warning: data was (partially) unrecoverable");

    client->last = number;

    /* Message output. */

    printf("<%u:%us> ", number, get32(body + 16));

    for (int i = 0; i < SYM_NICK_LEN && body[24 + i]; i++)
        putchar(clean(body[24 + i]));

    printf("> ");

    for (uint32_t i = 0; i < length; i++)
        putchar(clean(body[32 + i]));

    putchar('\n');

    if (body[6] & SYM_FLAG_ACK)
        client->next_send = 0;

    fflush(stdout);
}

/* ---------------------------------------------------------
 * Network reception
 * --------------------------------------------------------- */

static void receive_packet(struct sym_client *client)
{
    uint8_t packet[1500];

    ssize_t length = recv(
        client->socket,
        packet,
        sizeof(packet),
        0
    );

    if (length < 0) {
        if (errno != EINTR)
            perror("recv");

        return;
    }

    if (!valid_packet(client, packet, length))
        return;

    process_response(client, packet);
}

/* ---------------------------------------------------------
 * Event loop
 * --------------------------------------------------------- */

static int client_loop(struct sym_client *client)
{
    for (;;) {

        consume_input(client);

        if (client->input_eof &&
            !client->input_length &&
            !client->message_length)
            break;

        int64_t now = now_ms();

        if (now >= client->next_send)
            transmit(client);

        int64_t remaining = client->next_send - now_ms();

        struct pollfd fds[2] = {
            {
                .fd = client->socket,
                .events = POLLIN
            },
            {
                .fd = (!client->input_eof &&
                       client->input_length < sizeof(client->input))
                    ? STDIN_FILENO : -1,
                .events = POLLIN
            }
        };

        int timeout = remaining > 0
            ? (int)remaining
            : 0;

        int result = poll(fds, 2, timeout);

        if (result < 0) {
            if (errno == EINTR)
                continue;

            perror("poll");
            return -1;
        }

        if (fds[1].revents & (POLLIN | POLLHUP))
            read_input(client);

        if (fds[0].revents & POLLIN)
            receive_packet(client);

        if (fds[0].revents & (POLLERR | POLLNVAL)) {
            fprintf(stderr, "ICMP socket error\n");
            return -1;
        }
    }

    return 0;
}

/* ---------------------------------------------------------
 * Initialization
 * --------------------------------------------------------- */

static int client_init(
    struct sym_client *client,
    const char *ip,
    const char *nickname,
    uint8_t channel)
{
    memset(client, 0, sizeof(*client));

    client->channel = channel;

    memcpy(
        client->nickname,
        nickname,
        strnlen(nickname, SYM_NICK_LEN)
    );

    client->post_id = (uint16_t)(time(NULL) ^ getpid());

    client->target.sin_family = AF_INET;

    if (inet_pton(AF_INET, ip, &client->target.sin_addr) != 1) {
        fprintf(stderr, "bad ip\n");
        return -1;
    }

    client->socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_ICMP);

    if (client->socket < 0) {
        perror("ping socket (check net.ipv4.ping_group_range)");
        return -1;
    }

    if (connect(
        client->socket,
        (struct sockaddr *)&client->target,
        sizeof(client->target)
    ) < 0) {
        perror("connect");
        close(client->socket);
        return -1;
    }

    return 0;
}

/* ---------------------------------------------------------
 * Entry point
 * --------------------------------------------------------- */

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr,
            "usage: %s <ip> <nick> [channel]\n",
            argv[0]
        );

        return EXIT_FAILURE;
    }

    char *end = NULL;
    unsigned long channel = 0;

    if (argc > 3) {
        errno = 0;
        channel = strtoul(argv[3], &end, 10);

        if (errno || end == argv[3] || *end || channel > UINT8_MAX) {
            fprintf(stderr, "bad channel\n");
            return EXIT_FAILURE;
        }
    }

    struct sym_client client;

    if (client_init(
        &client,
        argv[1],
        argv[2],
        (uint8_t)channel
    ) < 0)
        return EXIT_FAILURE;

    int result = client_loop(&client);

    close(client.socket);

    return result == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
