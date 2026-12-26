#include "secret_tools.h"

#include <stddef.h>
#include <string.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static const rt_tool tools[] = {
    {"7z", "", "p", "", NULL, 0},
    {"7za", "", "p", "", NULL, 0},
    {"7zz", "", "p", "", NULL, 0},
    {"ack", "", "", "", NULL, RT_TOOL_SEARCHES},
    {"ag", "", "", "", NULL, RT_TOOL_SEARCHES},
    {"ash", "", "", "", NULL, RT_TOOL_SHELL},
    {"awk", "", "", "", NULL, RT_TOOL_SEARCHES},
    {"aws", "", "", "", NULL, 0},
    {"bash", "", "", "", NULL, RT_TOOL_SHELL},
    {"bcp", "P", "P", "", NULL, 0},
    {"buildah", "", "", "", NULL, RT_TOOL_BUILDS},
    {"cargo", "", "", "", NULL, 0},
    {"cat", "", "", "", NULL, RT_TOOL_SEARCHES},
    {"chpasswd", "", "", "", NULL, RT_TOOL_READS_SECRET},
    {"chroot", "", "", "", NULL, RT_TOOL_BUILDS},
    {"codecov", "t", "", "", NULL, 0},
    {"command", "", "", "", NULL, RT_TOOL_STARTS_ANOTHER},
    {"concurrently", "", "", "", NULL, RT_TOOL_RUNS_TEXT},
    {"cp", "", "", "", NULL, RT_TOOL_SEARCHES},
    {"cqlsh", "p", "", "", NULL, 0},
    {"cryptsetup", "", "", "", NULL, RT_TOOL_READS_SECRET},
    {"curl", "b", "b", "uUE", "ACDFHKPQTXYcdehmortwxyz", 0},
    {"dash", "", "", "", NULL, RT_TOOL_SHELL},
    {"docker", "", "", "", NULL, RT_TOOL_BUILDS},
    {"docker-compose", "", "", "", NULL, RT_TOOL_BUILDS},
    {"dotnet", "k", "", "", NULL, 0},
    {"doveadm", "p", "", "", NULL, 0},
    {"echo", "", "", "", NULL, RT_TOOL_WRITES},
    {"egrep", "", "", "", NULL, RT_TOOL_SEARCHES},
    {"env", "", "", "", NULL, RT_TOOL_STARTS_ANOTHER},
    {"eval", "", "", "", NULL, RT_TOOL_RUNS_TEXT},
    {"exec", "", "", "", NULL, RT_TOOL_STARTS_ANOTHER},
    {"fgrep", "", "", "", NULL, RT_TOOL_SEARCHES},
    {"find", "", "", "", NULL, RT_TOOL_SEARCHES},
    {"fish", "", "", "", NULL, RT_TOOL_SHELL},
    {"gh", "", "", "", NULL, RT_TOOL_HAS_MESSAGES},
    {"git", "", "", "", NULL, RT_TOOL_HAS_MESSAGES | RT_TOOL_STARTS_ANOTHER},
    {"glab", "", "", "", NULL, RT_TOOL_HAS_MESSAGES},
    {"gmake", "", "", "", NULL, RT_TOOL_NAMES_KEYS},
    {"grep", "", "", "", NULL, RT_TOOL_SEARCHES},
    {"hg", "", "", "", NULL, RT_TOOL_HAS_MESSAGES},
    {"htpasswd", "", "", "", NULL, 0},
    {"http", "", "", "a", NULL, 0},
    {"https", "", "", "a", NULL, 0},
    {"ipmitool", "P", "P", "", NULL, 0},
    {"jq", "", "", "", NULL, RT_TOOL_SEARCHES},
    {"kinit", "", "", "", NULL, RT_TOOL_READS_SECRET},
    {"ksh", "", "", "", NULL, RT_TOOL_SHELL},
    {"ldapadd", "w", "w", "", "DHOPRSUXYefopy", 0},
    {"ldapdelete", "w", "w", "", "DHOPRSUXYefopyz", 0},
    {"ldapmodify", "w", "w", "", "DHOPRSUXYefopy", 0},
    {"ldappasswd", "asw", "asw", "", "DHOPRUXYeoptT", 0},
    {"ldapsearch", "w", "w", "", "DFHOPRSTUXYabdefhlopsyz", 0},
    {"ldapwhoami", "w", "w", "", "DHOPRUXYeopy", 0},
    {"lftp", "", "", "u", NULL, 0},
    {"ls", "", "", "", NULL, RT_TOOL_SEARCHES},
    {"make", "", "", "", NULL, RT_TOOL_NAMES_KEYS},
    {"man", "", "", "", NULL, RT_TOOL_SEARCHES},
    {"mariadb", "", "p", "", "DPSehu", 0},
    {"mariadb-dump", "", "p", "", "PSehruw", 0},
    {"mc", "", "", "", NULL, 0},
    {"mkpasswd", "", "", "", NULL, 0},
    {"mongo", "p", "", "", NULL, 0},
    {"mongodump", "p", "", "", NULL, 0},
    {"mongoexport", "p", "", "", NULL, 0},
    {"mongoimport", "p", "", "", NULL, 0},
    {"mongorestore", "p", "", "", NULL, 0},
    {"mongosh", "p", "", "", NULL, 0},
    {"mosquitto_pub", "P", "", "", NULL, 0},
    {"mosquitto_sub", "P", "", "", NULL, 0},
    {"mv", "", "", "", NULL, RT_TOOL_SEARCHES},
    {"mysql", "", "p", "", "DPSehu", 0},
    {"mysqladmin", "", "p", "", "PShiuw", 0},
    {"mysqldump", "", "p", "", "PSehruw", 0},
    {"mysqlimport", "", "p", "", "PSchu", 0},
    {"mysqlsh", "", "p", "", NULL, 0},
    {"nerdctl", "", "", "", NULL, RT_TOOL_BUILDS},
    {"net", "", "", "", NULL, 0},
    {"net1", "", "", "", NULL, 0},
    {"nice", "", "", "", NULL, RT_TOOL_STARTS_ANOTHER},
    {"nohup", "", "", "", NULL, RT_TOOL_STARTS_ANOTHER},
    {"openssl", "kK", "", "", NULL, 0},
    {"ovsx", "p", "", "", NULL, 0},
    {"passwd", "", "", "", NULL, RT_TOOL_READS_SECRET},
    {"podman", "", "", "", NULL, RT_TOOL_BUILDS},
    {"poetry", "", "", "", NULL, 0},
    {"printf", "", "", "", NULL, RT_TOOL_WRITES},
    {"psexec", "p", "", "", NULL, 0},
    {"pulumi", "", "", "", NULL, 0},
    {"rabbitmqctl", "", "", "", NULL, 0},
    {"rar", "", "p", "", NULL, 0},
    {"rclone", "", "", "", NULL, 0},
    {"rdesktop", "p", "", "", NULL, 0},
    {"redis-cli", "a", "", "", NULL, 0},
    {"rg", "", "", "", NULL, RT_TOOL_SEARCHES},
    {"rm", "", "", "", NULL, RT_TOOL_SEARCHES},
    {"rpcclient", "", "", "U", NULL, 0},
    {"security", "pwPk", "", "", NULL, 0},
    {"sed", "", "", "", NULL, RT_TOOL_SEARCHES},
    {"setpriv", "", "", "", NULL, RT_TOOL_BUILDS},
    {"sh", "", "", "", NULL, RT_TOOL_SHELL},
    {"slappasswd", "s", "s", "", NULL, 0},
    {"smbclient", "", "", "U", NULL, 0},
    {"snmpget", "cAX", "", "", NULL, 0},
    {"snmpwalk", "cAX", "", "", NULL, 0},
    {"snyk", "", "", "", NULL, 0},
    {"sqlcmd", "P", "P", "", NULL, 0},
    {"ssh", "", "", "", NULL, RT_TOOL_RUNS_TEXT},
    {"ssh-keygen", "NP", "NP", "", "CDEFIJKMORTVWYabfijmnrstwz", 0},
    {"sshpass", "p", "p", "", "Pdf", 0},
    {"su", "", "", "", NULL, RT_TOOL_SHELL},
    {"sudo", "", "", "", NULL, RT_TOOL_STARTS_ANOTHER},
    {"svn", "", "", "", NULL, RT_TOOL_HAS_MESSAGES},
    {"time", "", "", "", NULL, RT_TOOL_STARTS_ANOTHER},
    {"twine", "p", "", "", NULL, 0},
    {"unrar", "", "p", "", NULL, 0},
    {"unzip", "P", "P", "", "dx", 0},
    {"useradd", "p", "", "", NULL, 0},
    {"usermod", "p", "", "", NULL, 0},
    {"uv", "", "", "", NULL, 0},
    {"vault", "", "", "", NULL, RT_TOOL_KEEPS_SECRETS},
    {"vercel", "t", "", "", NULL, 0},
    {"vsce", "p", "", "", NULL, 0},
    {"watch", "", "", "", NULL, RT_TOOL_RUNS_TEXT},
    {"wpa_passphrase", "", "", "", NULL, 0},
    {"xargs", "", "", "", NULL, RT_TOOL_STARTS_ANOTHER},
    {"xfreerdp", "", "", "", NULL, 0},
    {"xh", "", "", "a", NULL, 0},
    {"yq", "", "", "", NULL, RT_TOOL_SEARCHES},
    {"zgrep", "", "", "", NULL, RT_TOOL_SEARCHES},
    {"zip", "P", "P", "", "Obinstx", 0},
    {"zsh", "", "", "", NULL, RT_TOOL_SHELL},
};

const rt_tool *rt_find_tool(const char *path, const char *end) {
    const char *name = end;
    while (name > path && name[-1] != '/' && name[-1] != '\\') name--;
    size_t n = (size_t)(end - name);
    if (n > 4 && memcmp(end - 4, ".exe", 4) == 0) n -= 4;
    if (n < 2 || n > 14) return NULL;
    for (size_t i = 0; i < COUNT(tools); i++) {
        const char *other = tools[i].name;
        if (*other == *name && strlen(other) == n && memcmp(other, name, n) == 0) return &tools[i];
    }
    return NULL;
}

unsigned rt_words_until_secret(const rt_tool *tool, const char *word, const char *end) {
    static const struct {
        const char *tool;
        const char *word;
        unsigned count;
    } places[] = {
        {"cargo", "login", 1},
        {"mc", "add", 3},
        {"mc", "set", 3},
        {"mkpasswd", NULL, 1},
        {"net", "user", 2},
        {"net1", "user", 2},
        {"openssl", "passwd", 1},
        {"pulumi", "set", 2},
        {"rabbitmqctl", "add_user", 2},
        {"rabbitmqctl", "authenticate_user", 2},
        {"rabbitmqctl", "change_password", 2},
        {"rclone", "obscure", 1},
        {"snyk", "auth", 1},
        {"vault", "login", 1},
        {"wpa_passphrase", NULL, 2},
    };
    if (!tool) return 0;
    for (size_t i = 0; i < COUNT(places); i++) {
        if (strcmp(places[i].tool, tool->name) != 0 || !places[i].word != !word) continue;
        if (!word) return places[i].count;
        size_t n = strlen(places[i].word);
        if (n == (size_t)(end - word) && memcmp(places[i].word, word, n) == 0) {
            return places[i].count;
        }
    }
    return 0;
}

bool rt_is_tool(const rt_tool *tool, const char *name) {
    return tool && strcmp(tool->name, name) == 0;
}
