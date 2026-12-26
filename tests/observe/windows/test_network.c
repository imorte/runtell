/* Tests of the network, with a probe of our own and with programs that people use. */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>

#include "addresses.h"
#include "run.h"

#include <process.h>
#include <stdlib.h>
#include <string.h>

/* ---- One line for every event ---- */

/* The probe prints its ports in the last line. The first one is A, the next B, and so on. */
static char letter(const outcome *o, int port) {
    char *list = strstr(o->output, "ports");
    if (!port) return '0';
    for (char name = 'A'; list && (list = strchr(list, ' ')) != NULL; name++) {
        if (strtol(list, &list, 10) == port) return name;
    }
    return '?';
}

static char *network(const outcome *o) {
    size_t capacity = 1 << 16, used = 0, length = strlen(home_utf8);
    char *text = calloc(1, capacity);
    if (!text) die("memory");
    for (size_t i = 0; i < o->record.count && used < capacity / 2; i++) {
        const rt_event *e = &o->record.events[i];
        if (e->type == RT_EVENT_GAP) {
            used += (size_t)snprintf(text + used, capacity - used, "gap %s %u\n",
                                     rt_gap_reason_name(e->u.gap.reason), e->u.gap.lost);
        }
        if (e->type != RT_EVENT_NET) continue;
        used += (size_t)snprintf(text + used, capacity - used, "%s %s", rt_net_op_name(e->u.net.op),
                                 rt_result_name(e->u.net.result));
        if (e->u.net.host) {
            used += (size_t)snprintf(text + used, capacity - used, " %s", e->u.net.host);
        }
        for (int k = 0; e->u.net.addrs && e->u.net.addrs[k]; k++) {
            used += (size_t)snprintf(text + used, capacity - used, " %s", e->u.net.addrs[k]);
        }
        if (e->u.net.op != RT_NET_RESOLVE) {
            const char *addr = e->u.net.addr ? e->u.net.addr : "nowhere";
            if (strncmp(addr, home_utf8, length) == 0) addr += length + 1;
            used += (size_t)snprintf(text + used, capacity - used, " %s %s %c",
                                     rt_net_proto_name(e->u.net.proto), addr,
                                     letter(o, e->u.net.port));
        }
        used += (size_t)snprintf(text + used, capacity - used, "\n");
    }
    return text;
}

/* ---- Addresses ---- */

/* Our own way to write them against the one of Windows, for many that have zeros in them. */
void test_addresses(void) {
    static const struct {
        unsigned char bytes[16];
        const char *text;
    } special[] = {
        {{0}, "::"},
        {{[15] = 1}, "::1"},
        {{[10] = 0xff, [11] = 0xff, [12] = 1, [13] = 20, [14] = 0, [15] = 255}, "1.20.0.255"},
        /* Here Windows and Unix differ. */
        {{0xfe, 0x80, [10] = 0x5e, [11] = 0xfe, [12] = 1, [13] = 2, [14] = 3, [15] = 4},
         "fe80::5efe:102:304"},
        {{[12] = 1, [13] = 2, [14] = 3, [15] = 4}, "::1.2.3.4"},
    };
    rt_address a;
    char seen[RT_IP_TEXT], expected[100];
    unsigned long long seed = 20261226;
    memset(&a, 0, sizeof a);
    a.any.sa_family = AF_INET6;
    for (size_t i = 0; i < COUNT(special); i++) {
        memcpy(&a.ipv6.sin6_addr, special[i].bytes, 16);
        CHECK(rt_ip_text(seen, &a.any, sizeof a.ipv6));
        if (strcmp(seen, special[i].text) != 0) {
            printf("%s instead of %s\n", seen, special[i].text);
            failures++;
        }
    }
    for (int round = 0; round < 100000 && failures < 10; round++) {
        static const unsigned short values[] = {0, 0, 0, 1, 0x20, 0x300, 0xabcd, 0xffff};
        for (int i = 0; i < 8; i++) {
            seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
            a.ipv6.sin6_addr.u.Word[i] = htons(values[seed >> 40 & 7]);
        }
        inet_ntop(AF_INET6, &a.ipv6.sin6_addr, expected, sizeof expected);
        if (strchr(expected, '.') || strncmp(expected, "::ffff:", 7) == 0) continue;
        rt_ip_text(seen, &a.any, sizeof a.ipv6);
        if (strcmp(seen, expected) != 0) {
            printf("%s instead of %s\n", seen, expected);
            failures++;
        }
    }
    a.ipv4.sin_family = AF_INET;
    a.ipv4.sin_addr.s_addr = htonl(0x0a00ff63);
    a.ipv4.sin_port = htons(65535);
    CHECK(rt_ip_text(seen, &a.any, sizeof a.ipv4) && strcmp(seen, "10.0.255.99") == 0);
    CHECK(rt_ip_port(&a.any) == 65535);
    CHECK(!rt_ip_text(seen, &a.any, 4)); /* cut off */
}

/* ---- Every function ---- */

static const struct {
    const wchar_t *arguments;
    const char *expected;
} each[] = {
    {L"connections", "listen ok tcp 127.0.0.1 B\n"
                     "connect ok tcp 127.0.0.1 B\n"
                     "connect ok tcp 127.0.0.1 B\n"
                     "connect refused tcp 127.0.0.1 A\n"},
    {L"connections6", "listen ok tcp ::1 A\n"
                      "listen ok tcp 127.0.0.1 B\n"
                      "connect ok tcp ::1 A\n"
                      "connect ok tcp 127.0.0.1 B\n"
                      "listen ok tcp :: C\n"},
    {L"listening", "listen ok tcp 127.0.0.1 B\n"
                   "listen in-use tcp 127.0.0.1 B\n"
                   "listen error tcp nowhere 0\n"
                   "listen ok udp 127.0.0.1 A\n"
                   "listen in-use udp 127.0.0.1 A\n"
                   "listen unreachable udp 192.0.2.1 0\n"},
    {L"later ask", "listen ok tcp 127.0.0.1 A\n"
                   "connect pending tcp 127.0.0.1 A\n"
                   "connect ok tcp 127.0.0.1 A\n"},
    {L"later ask-refused", "connect pending tcp 127.0.0.1 A\n"
                           "connect refused tcp 127.0.0.1 A\n"},
    {L"later again", "listen ok tcp 127.0.0.1 A\n"
                     "connect pending tcp 127.0.0.1 A\n"
                     "connect ok tcp 127.0.0.1 A\n"},
    {L"later events", "listen ok tcp 127.0.0.1 A\n"
                      "connect pending tcp 127.0.0.1 A\n"
                      "connect ok tcp 127.0.0.1 A\n"},
    {L"later events-refused", "connect pending tcp 127.0.0.1 A\n"
                              "connect refused tcp 127.0.0.1 A\n"},
    /* The program never asks. When it closes the socket, it is still known if it is connected. */
    {L"later never", "listen ok tcp 127.0.0.1 A\n"
                     "connect pending tcp 127.0.0.1 A\n"
                     "connect ok tcp 127.0.0.1 A\n"},
    {L"later never-refused", "connect pending tcp 127.0.0.1 A\n"},
    {L"later early-refused", "connect pending tcp 127.0.0.1 A\n"},
    {L"overlapped port", "listen ok tcp 127.0.0.1 A\n"
                         "connect pending tcp 127.0.0.1 A\n"
                         "connect ok tcp 127.0.0.1 A\n"},
    {L"overlapped port-refused", "connect pending tcp 127.0.0.1 A\n"
                                 "connect refused tcp 127.0.0.1 A\n"},
    {L"overlapped many-refused", "connect pending tcp 127.0.0.1 A\n"
                                 "connect refused tcp 127.0.0.1 A\n"},
    {L"overlapped socket", "listen ok tcp 127.0.0.1 A\n"
                           "connect pending tcp 127.0.0.1 A\n"
                           "connect ok tcp 127.0.0.1 A\n"},
    {L"overlapped file-refused", "connect pending tcp 127.0.0.1 A\n"
                                 "connect refused tcp 127.0.0.1 A\n"},
    {L"overlapped cancel-refused", "connect pending tcp 127.0.0.1 A\n"},
    {L"overlapped update", "listen ok tcp 127.0.0.1 A\n"
                           "connect pending tcp 127.0.0.1 A\n"
                           "connect ok tcp 127.0.0.1 A\n"},
    {L"overlapped never-refused", "connect pending tcp 127.0.0.1 A\n"},
    /* A and so on are sockets that wait for datagrams, but nobody was told their ports. */
    {L"datagrams", "connect ok udp 127.0.0.1 A\n"
                   "connect ok udp 127.0.0.1 B\n"
                   "connect ok udp 127.0.0.1 C\n"
                   "connect ok udp 127.0.0.1 D\n"
                   "connect ok udp ::1 E\n"
                   "connect ok udp 127.0.0.1 F\n"},
    {L"unix", "listen ok unix here.sock 0\n"
              "connect ok unix here.sock 0\n"
              "connect missing unix none.sock 0\n"
              "connect missing unix no-dir\\none.sock 0\n"
              "listen in-use unix here.sock 0\n"
              "connect refused unix here.sock 0\n"},
    {L"names", "listen ok tcp 127.0.0.1 A\n"
               "resolve ok localhost ::1 127.0.0.1\n"
               "resolve missing no-such-host.invalid\n"
               "resolve ok LocalHost ::1 127.0.0.1\n"
               "resolve ok localhost 127.0.0.1\n"
               "resolve missing no-such-host.invalid\n"
               "resolve ok localhost ::1 127.0.0.1\n"
               "resolve missing no-such-host.invalid\n"
               "resolve ok localhost ::1 127.0.0.1\n"
               "resolve missing no-such-host.invalid\n"
               "resolve ok localhost ::1 127.0.0.1\n"
               "resolve missing no-such-host.invalid\n"
               "connect ok localhost tcp 127.0.0.1 A\n"
               "connect missing no-such-host.invalid tcp nowhere ?\n"
               "connect ok tcp 127.0.0.1 A\n"},
};

/* The last line has the ports, which are different every time. */
static size_t without_ports(const char *output) {
    const char *ports = strstr(output, "\nports");
    return ports ? (size_t)(ports - output) : strlen(output);
}

static void network_of(const wchar_t *probe) {
    for (size_t i = 0; i < COUNT(each); i++) {
        wchar_t line[1000];
        int before = failures;
        swprintf(line, 1000, L"\"%ls\" %ls", probe, each[i].arguments);
        DWORD code = run_line(line, L"plain.txt", NULL, NULL);
        char *plain = load(join(base, L"plain.txt"));
        swprintf(line, 1000, L"\"%ls\" %ls", probe, each[i].arguments);
        outcome o = run_typed(NULL, line);
        char *seen = network(&o);
        CHECK(o.tool_code == 0 && o.record.code == code && code == 0 && o.left == 0);
        size_t n = without_ports(plain);
        if (without_ports(o.output) != n || memcmp(o.output, plain, n) != 0) {
            printf("--- output without Runtell\n%s--- with it\n%s", plain, o.output);
            failures++;
        }
        if (strcmp(seen, each[i].expected) != 0) {
            printf("--- expected\n%s--- seen\n%s--- output\n%s---\n", each[i].expected, seen,
                   o.output);
            failures++;
        }
        if (wcscmp(each[i].arguments, L"unix") == 0) {
            check_files(&o, "write ok here.sock\ndelete ok here.sock\n");
        }
        if (failures != before) printf("^^^ %ls\n%s\n", each[i].arguments, o.output);
        free(seen);
        free(plain);
        release(&o);
    }

    /* It is killed while it waits for an answer. */
    outcome o = RUN(probe64, L"kill-after", L"1000", probe, L"blocked");
    char *seen = network(&o);
    if (strcmp(seen, "connect pending tcp 127.0.0.1 ?\n") != 0) {
        printf("killed while it connects: %s", seen);
        dump(&o, 200);
        failures++;
    }
    free(seen);
    release(&o);
}

static bool loads(const outcome *o, const char *library) {
    for (size_t i = 0; i < o->record.count; i++) {
        const rt_event *e = &o->record.events[i];
        if (e->type != RT_EVENT_FILE || e->u.file.op != RT_FILE_LOAD) continue;
        const char *name = strrchr(e->u.file.path, '\\');
        if (name && _stricmp(name + 1, library) == 0) return true;
    }
    return false;
}

void test_network(void) {
    wchar_t net[MAX_PATH];
    wcscpy(wcsrchr(wcscpy(net, probe64), L'\\') + 1, L"net64.exe");
    network_of(net);

    /* A program that does not need the network does not get it from us. */
    outcome o = RUN(probe64, L"exit", L"0");
    CHECK(!loads(&o, "ws2_32.dll") && !loads(&o, "mswsock.dll"));
    release(&o);
}

void test_network32(void) {
    wchar_t net[MAX_PATH];
    wcscpy(wcsrchr(wcscpy(net, probe32), L'\\') + 1, L"net32.exe");
    network_of(net);
}

/* ---- Programs that people use ---- */

static int server_port;

/* Answers everything with "ok". */
static unsigned __stdcall serve(void *listener) {
    static const char answer[] = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n"
                                 "Content-Type: text/plain\r\n\r\nok";
    for (;;) {
        char request[8000];
        SOCKET s = accept((SOCKET)listener, NULL, NULL);
        if (s == INVALID_SOCKET) return 0;
        if (recv(s, request, sizeof request, 0) > 0) send(s, answer, sizeof answer - 1, 0);
        shutdown(s, SD_SEND);
        while (recv(s, request, sizeof request, 0) > 0) continue;
        closesocket(s);
    }
}

/* On both addresses of localhost at the same port. */
static void start_server(void) {
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) die("WSAStartup");
    for (int attempt = 0; attempt < 100; attempt++) {
        struct sockaddr_in v4 = {AF_INET};
        struct sockaddr_in6 v6 = {AF_INET6};
        int length = sizeof v4;
        SOCKET a = socket(AF_INET, SOCK_STREAM, 0), b = socket(AF_INET6, SOCK_STREAM, 0);
        v4.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        v6.sin6_addr = in6addr_loopback;
        if (bind(a, (struct sockaddr *)&v4, sizeof v4) != 0) die("bind");
        getsockname(a, (struct sockaddr *)&v4, &length);
        v6.sin6_port = v4.sin_port;
        if (bind(b, (struct sockaddr *)&v6, sizeof v6) == 0 && listen(a, 50) == 0 &&
            listen(b, 50) == 0) {
            _beginthreadex(NULL, 0, serve, (void *)a, 0, NULL);
            _beginthreadex(NULL, 0, serve, (void *)b, 0, NULL);
            server_port = ntohs(v4.sin_port);
            return;
        }
        closesocket(a);
        closesocket(b);
    }
    die("no port that is free for IPv4 and IPv6");
}

/* Whether the program has contacted a port of localhost with this result. */
static bool contacted(const outcome *o, int port, rt_result result) {
    for (size_t i = 0; i < o->record.count; i++) {
        const rt_event *e = &o->record.events[i];
        if (e->type == RT_EVENT_NET && e->u.net.op == RT_NET_CONNECT &&
            e->u.net.proto == RT_PROTO_TCP && e->u.net.port == port &&
            e->u.net.result == result && e->u.net.addr &&
            (strcmp(e->u.net.addr, "127.0.0.1") == 0 || strcmp(e->u.net.addr, "::1") == 0)) {
            return true;
        }
    }
    return false;
}

static bool resolved(const outcome *o, const char *host, rt_result result) {
    for (size_t i = 0; i < o->record.count; i++) {
        const rt_event *e = &o->record.events[i];
        if (e->type == RT_EVENT_NET && e->u.net.op == RT_NET_RESOLVE &&
            e->u.net.result == result && strcmp(e->u.net.host, host) == 0) {
            return true;
        }
    }
    return false;
}

static void save_with_port(const wchar_t *name, const char *format) {
    char text[4000];
    snprintf(text, sizeof text, format, server_port);
    save(name, text);
}

/* Port 1 is one where nobody listens. */
static const char node_client[] =
    "const http = require('http'), get = (o, f) => http.get(o, r => { r.resume();"
    " r.on('end', f); }).on('error', e => { console.log(e.code); f(); });\n"
    "const server = http.createServer((q, r) => r.end('ok')).listen(0, '127.0.0.1', () =>\n"
    "  get({host: '127.0.0.1', port: server.address().port}, () => { server.close();\n"
    "    get({host: 'localhost', port: %d}, () => get({host: '127.0.0.1', port: 1}, () => {}))}));"
    "\n";
static const char python_client[] =
    "import asyncio, socket, urllib.request\n"
    "print(urllib.request.urlopen('http://localhost:%d/').read())\n"
    "async def main():\n"
    "    for port in PORTS:\n"
    "        try:\n"
    "            r, w = await asyncio.open_connection('127.0.0.1', port)\n"
    "            w.close()\n"
    "            print('connected')\n"
    "        except OSError as e: print(type(e).__name__)\n";
static const char go_client[] =
    "package main\nimport (\"fmt\"; \"io\"; \"net/http\"; \"net\")\nfunc main() {\n"
    "r, err := http.Get(\"http://localhost:%d/\")\nif err != nil { panic(err) }\n"
    "b, _ := io.ReadAll(r.Body)\nfmt.Println(string(b))\n"
    "_, err = net.Dial(\"tcp\", \"127.0.0.1:1\")\nfmt.Println(err != nil)\n}\n";

void test_programs(void) {
    enum { REFUSED = 1, RESOLVES = 2, MISSING = 4, NOWHERE = 8 };
    static const struct {
        const char *name;
        const wchar_t *line; /* %d is the port of our server */
        int expected;
    } programs[] = {
        {"node", L"node client.js", REFUSED | RESOLVES},
        {"python", L"python client.py", REFUSED | RESOLVES},
        {"go", L".\\client.exe", REFUSED | RESOLVES},
        /* It knows the addresses of localhost by itself. */
        {"curl", L"C:\\Windows\\System32\\curl.exe -s http://localhost:%d/ http://127.0.0.1:1/",
         REFUSED},
        {"curl, no such host", L"C:\\Windows\\System32\\curl.exe -s http://no-such-host.invalid/",
         MISSING | NOWHERE},
        {"git", L"git ls-remote http://localhost:%d/x.git", 0},
        {"bash", L"\"C:\\Program Files\\Git\\bin\\bash.exe\" client.sh", 0},
        {"Windows PowerShell", L"powershell -NoProfile -File client.ps1", RESOLVES},
        {"WinHTTP", L"powershell -NoProfile -File winhttp.ps1", REFUSED},
        {"PowerShell", L"pwsh -NoProfile -File client7.ps1", REFUSED | RESOLVES},
    };
    char script[4000];
    SetEnvironmentVariableW(L"POWERSHELL_TELEMETRY_OPTOUT", L"1");
    SetEnvironmentVariableW(L"POWERSHELL_UPDATECHECK", L"Off");
    SetEnvironmentVariableW(L"GOTOOLCHAIN", L"local");
    SetEnvironmentVariableW(L"GOPROXY", L"off");
    SetEnvironmentVariableW(L"CGO_ENABLED", L"0");
    start_server();
    save_with_port(L"client.js", node_client);
    snprintf(script, sizeof script, python_client, server_port);
    char *ports = strstr(script, "PORTS");
    char rest[4000], list[40];
    strcpy(rest, ports + 5);
    snprintf(list, sizeof list, "(%d, 1)", server_port);
    strcat(strcpy(ports, list), rest);
    strcat(script, "asyncio.run(main())\n");
    save(L"client.py", script);
    save_with_port(L"client.go", go_client);
    save_with_port(L"client.sh", "exec 3<>/dev/tcp/127.0.0.1/%d && echo connected\n");
    save_with_port(L"client.ps1", "[Net.WebRequest]::DefaultWebProxy = $null\n"
                                  "(Invoke-WebRequest -UseBasicParsing http://localhost:%d/)"
                                  ".StatusCode\n");
    save_with_port(L"client7.ps1", "(Invoke-WebRequest -NoProxy http://localhost:%d/).StatusCode\n"
                                   "try { Invoke-WebRequest -NoProxy http://127.0.0.1:1/ } "
                                   "catch { 'refused' }\n");
    save_with_port(L"winhttp.ps1", "$r = New-Object -ComObject WinHttp.WinHttpRequest.5.1\n"
                                   "$r.SetProxy(1); $r.Open('GET', 'http://127.0.0.1:%d/')\n"
                                   "$r.Send(); $r.ResponseText\n"
                                   "$r.Open('GET', 'http://127.0.0.1:1/')\n"
                                   "try { $r.Send() } catch { 'refused' }\n");
    wchar_t build[] = L"cmd.exe /c go build -o client.exe client.go";
    DWORD built = run_line(build, L"plain.txt", NULL, NULL);
    char *messages = load(join(base, L"plain.txt"));
    printf("go build: %lu %s\n", built, messages);
    free(messages);

    for (size_t i = 0; i < COUNT(programs); i++) {
        wchar_t line[1000], again[1000];
        int before = failures;
        swprintf(line, 1000, programs[i].line, server_port);
        swprintf(again, 1000, L"cmd.exe /d /s /c \"%ls\"", line);
        DWORD code = run_line(again, L"plain.txt", NULL, NULL);
        char *plain = load(join(base, L"plain.txt"));
        outcome o = run_typed(NULL, line);
        char *seen = network(&o);
        printf("=== %s: %lu\n%s%s", programs[i].name, code, o.output, seen);
        CHECK(o.tool_code == 0 && o.record.code == code);
        CHECK(strcmp(o.output, plain) == 0);
        CHECK(contacted(&o, server_port, RT_RESULT_OK) == !(programs[i].expected & NOWHERE));
        CHECK(!(programs[i].expected & REFUSED) || contacted(&o, 1, RT_RESULT_REFUSED));
        CHECK(!(programs[i].expected & RESOLVES) || resolved(&o, "localhost", RT_RESULT_OK));
        CHECK(!(programs[i].expected & MISSING) ||
              resolved(&o, "no-such-host.invalid", RT_RESULT_MISSING));
        if (failures != before) {
            printf("--- output without Runtell\n%s", plain);
            dump(&o, 0);
        }
        free(seen);
        free(plain);
        release(&o);
    }
}
