/*
 * broker.c — Serveur de courtage boursier
 * Licence MIASHS L3 — Programmation systèmes et réseaux
 *
 * Compilation Linux/macOS : gcc -o broker broker.c -lpthread
 * Compilation Windows     : gcc -o broker.exe broker.c -lws2_32 -lpthread
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <errno.h>

/* ─── Portabilité Windows / Linux ───────────── */
#ifdef _WIN32
    #include <winsock2.h>
    #include <ws2tcpip.h>
    typedef int socklen_t;
    #define close       closesocket
    #define strcasecmp  _stricmp
#else
    #include <unistd.h>
    #include <sys/socket.h>
    #include <netinet/in.h>
    #include <arpa/inet.h>
    #include <signal.h>
#endif

#include <pthread.h>

/* ─── Configuration ─────────────────────────── */
#define PORT        8080
#define MAX_CLIENTS 10
#define BUF_SIZE    1024
#define LOG_FILE    "broker.log"

/* ─── Données du marché ─────────────────────── */
typedef struct {
    char   ticker[8];
    double price;
    int    qty;
} Stock;

static Stock stocks[] = {
    { "AAPL",  185.50, 100 },
    { "MSFT",  420.30,  80 },
    { "GOOGL", 175.20,  50 },
    { "AMZN",  195.00,  60 },
    { "NVDA",  870.00,  30 },
};
static const int NB_STOCKS     = (int)(sizeof(stocks) / sizeof(stocks[0]));
static double    server_funds  = 100000.0;   /* trésorerie du broker */

static pthread_mutex_t market_mutex = PTHREAD_MUTEX_INITIALIZER;
static FILE           *log_fp       = NULL;
static pthread_mutex_t log_mutex    = PTHREAD_MUTEX_INITIALIZER;

/* ─── Logs ──────────────────────────────────── */
static void log_event(const char *client_ip, const char *msg) {
    time_t     now = time(NULL);
    struct tm *t   = localtime(&now);
    char       ts[32];
    strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", t);

    /* Affichage console */
    printf("[%s] [%s] %s\n", ts, client_ip, msg);
    fflush(stdout);

    /* Écriture dans le fichier (flush immédiat pour résister aux crashs) */
    pthread_mutex_lock(&log_mutex);
    if (log_fp) {
        fprintf(log_fp, "[%s] [%s] %s\n", ts, client_ip, msg);
        fflush(log_fp);
    }
    pthread_mutex_unlock(&log_mutex);
}

/* ─── Envoi réseau ──────────────────────────── */
static int send_all(int fd, const char *buf, size_t len) {
    size_t sent = 0;
    while (sent < len) {
#ifdef _WIN32
        int n = send(fd, buf + sent, (int)(len - sent), 0);
#else
        ssize_t n = send(fd, buf + sent, len - sent, MSG_NOSIGNAL);
#endif
        if (n <= 0) return -1;
        sent += (size_t)n;
    }
    return 0;
}

static void send_str(int fd, const char *msg) {
    send_all(fd, msg, strlen(msg));
}

/* ─── Recherche d'un ticker ─────────────────── */
static int find_stock(const char *ticker) {
    for (int i = 0; i < NB_STOCKS; i++)
        if (strcasecmp(stocks[i].ticker, ticker) == 0) return i;
    return -1;
}

/* ─── Commandes ─────────────────────────────── */

/* LIST : affiche tout le marché */
static void cmd_list(int fd, const char *ip) {
    char buf[BUF_SIZE];
    int  off = 0;

    off += snprintf(buf + off, sizeof(buf) - off,
        "=== MARCHE ===\n"
        "%-6s  %-10s  %s\n"
        "-------------------------------\n",
        "TICKER", "PRIX", "DISPO");

    pthread_mutex_lock(&market_mutex);
    for (int i = 0; i < NB_STOCKS; i++)
        off += snprintf(buf + off, sizeof(buf) - off,
            "%-6s  %8.2f $  qty:%d\n",
            stocks[i].ticker, stocks[i].price, stocks[i].qty);
    pthread_mutex_unlock(&market_mutex);

    send_str(fd, buf);
    log_event(ip, "LIST");
}

/* INFO <ticker> : prix et stock d'un produit */
static void cmd_info(int fd, const char *ip, const char *ticker) {
    char buf[BUF_SIZE];

    pthread_mutex_lock(&market_mutex);
    int idx = find_stock(ticker);

    if (idx < 0)
        snprintf(buf, sizeof(buf), "ERREUR: action '%s' inconnue.\n", ticker);
    else
        snprintf(buf, sizeof(buf),
            "INFO %s -> %.2f $ (disponible: %d)\n",
            stocks[idx].ticker, stocks[idx].price, stocks[idx].qty);

    pthread_mutex_unlock(&market_mutex);

    send_str(fd, buf);
    log_event(ip, "INFO");
}

/* BUY <ticker> <qty> : le client achète, le broker encaisse */
static void cmd_buy(int fd, const char *ip, const char *ticker, int qty) {
    char buf[BUF_SIZE];

    if (qty <= 0) {
        send_str(fd, "ERREUR: quantite invalide.\n");
        return;
    }

    pthread_mutex_lock(&market_mutex);
    int idx = find_stock(ticker);

    if (idx < 0) {
        snprintf(buf, sizeof(buf), "ERREUR: action '%s' inconnue.\n", ticker);
    } else if (stocks[idx].qty < qty) {
        snprintf(buf, sizeof(buf),
            "ERREUR: Stock insuffisant (%d disponibles, %d demandes).\n",
            stocks[idx].qty, qty);
    } else {
        double cost      = qty * stocks[idx].price;
        stocks[idx].qty -= qty;
        server_funds    += cost;
        snprintf(buf, sizeof(buf),
            "ACHAT OK: %d x %s = %.2f $\n",
            qty, stocks[idx].ticker, cost);
    }
    pthread_mutex_unlock(&market_mutex);

    send_str(fd, buf);
    log_event(ip, "BUY");
}

/* SELL <ticker> <qty> : le client vend, le broker rachète */
static void cmd_sell(int fd, const char *ip, const char *ticker, int qty) {
    char buf[BUF_SIZE];

    if (qty <= 0) {
        send_str(fd, "ERREUR: quantite invalide.\n");
        return;
    }

    pthread_mutex_lock(&market_mutex);
    int idx = find_stock(ticker);

    if (idx < 0) {
        snprintf(buf, sizeof(buf), "ERREUR: action '%s' inconnue.\n", ticker);
    } else {
        double gain = qty * stocks[idx].price;

        /* Vérification : le broker a-t-il les fonds pour racheter ? */
        if (server_funds < gain) {
            snprintf(buf, sizeof(buf),
                "ERREUR: Broker sans fonds suffisants (%.2f $ dispo, %.2f $ requis).\n",
                server_funds, gain);
        } else {
            stocks[idx].qty += qty;
            server_funds    -= gain;
            snprintf(buf, sizeof(buf),
                "VENTE OK: %d x %s = %.2f $\n",
                qty, stocks[idx].ticker, gain);
        }
    }
    pthread_mutex_unlock(&market_mutex);

    send_str(fd, buf);
    log_event(ip, "SELL");
}

/* ─── Thread client ─────────────────────────── */
typedef struct {
    int  fd;
    char ip[INET_ADDRSTRLEN];
} ClientCtx;

static void *handle_client(void *arg) {
    ClientCtx *ctx = (ClientCtx *)arg;
    int        fd  = ctx->fd;
    char       ip[INET_ADDRSTRLEN];
    strcpy(ip, ctx->ip);
    free(ctx);

    log_event(ip, "CONNECTED");

    send_str(fd,
        "Bienvenue sur le Broker !\n"
        "Commandes: LIST | INFO <ticker> | BUY <ticker> <qty> | SELL <ticker> <qty> | QUIT\n");

    char buffer[BUF_SIZE];

    while (1) {
        int n = recv(fd, buffer, sizeof(buffer) - 1, 0);

        /* Déconnexion (propre ou inattendue) */
        if (n <= 0) break;

        buffer[n] = '\0';

        /* Parsing de la commande */
        char cmd[32]    = {0};
        char ticker[32] = {0};
        int  qty        = 0;
        sscanf(buffer, "%31s %31s %d", cmd, ticker, &qty);

        if      (strcasecmp(cmd, "LIST") == 0) cmd_list(fd, ip);
        else if (strcasecmp(cmd, "INFO") == 0) cmd_info(fd, ip, ticker);
        else if (strcasecmp(cmd, "BUY")  == 0) cmd_buy(fd, ip, ticker, qty);
        else if (strcasecmp(cmd, "SELL") == 0) cmd_sell(fd, ip, ticker, qty);
        else if (strcasecmp(cmd, "PORTFOLIO") == 0) log_event(ip, "PORTFOLIO consulte");
        else if (strcasecmp(cmd, "QUIT") == 0) break;
        else send_str(fd, "Commande inconnue. Tapez LIST pour commencer.\n");
    }

    log_event(ip, "DISCONNECTED");
    close(fd);
    return NULL;
}

/* ─── MAIN ──────────────────────────────────── */
int main(void) {

#ifdef _WIN32
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#else
    signal(SIGPIPE, SIG_IGN);   /* évite le crash si un client se déconnecte brusquement */
#endif

    /* Ouverture du fichier de log (mode append) */
    log_fp = fopen(LOG_FILE, "a");
    if (!log_fp) {
        perror("Impossible d'ouvrir broker.log");
        /* On continue quand même, les logs iront seulement en console */
    }

    /* Création du socket serveur */
    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0) { perror("socket"); return 1; }

    /* Réutilisation immédiate du port après redémarrage */
    int opt = 1;
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family      = AF_INET;
    addr.sin_port        = htons(PORT);
    addr.sin_addr.s_addr = INADDR_ANY;

    if (bind(server_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind");
        return 1;
    }
    if (listen(server_fd, MAX_CLIENTS) < 0) {
        perror("listen");
        return 1;
    }

    printf("=== Broker demarre sur le port %d ===\n", PORT);
    printf("Fonds initiaux du broker : %.2f $\n\n", server_funds);

    /* Boucle d'acceptation des clients */
    while (1) {
        struct sockaddr_in caddr;
        socklen_t          clen = sizeof(caddr);

        int cfd = accept(server_fd, (struct sockaddr *)&caddr, &clen);
        if (cfd < 0) {
            perror("accept");
            continue;
        }

        ClientCtx *ctx = malloc(sizeof(ClientCtx));
        if (!ctx) { close(cfd); continue; }

        ctx->fd = cfd;
        inet_ntop(AF_INET, &caddr.sin_addr, ctx->ip, sizeof(ctx->ip));

        pthread_t tid;
        if (pthread_create(&tid, NULL, handle_client, ctx) != 0) {
            perror("pthread_create");
            free(ctx);
            close(cfd);
            continue;
        }
        pthread_detach(tid);
    }

    close(server_fd);
    if (log_fp) fclose(log_fp);
    return 0;
}
