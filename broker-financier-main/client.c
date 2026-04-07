/*
 * client.c — Client Broker avec portefeuille (fonds + actions)
 * Licence MIASHS L3 — Programmation systèmes et réseaux
 *
 * Compilation Linux/macOS : gcc -o client client.c -lpthread
 * Compilation Windows     : gcc -o client.exe client.c -lws2_32 -lpthread
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ─── Portabilité Windows / Linux ───────────── */
#ifdef _WIN32
    #include <winsock2.h>
    #include <ws2tcpip.h>
    #include <windows.h>
    #ifdef _MSC_VER
        #pragma comment(lib, "ws2_32.lib")
    #endif
    #define close_socket(s)  closesocket(s)
    #define strcasecmp       _stricmp
    #define strncasecmp      _strnicmp
    static void usleep(unsigned int us) { Sleep(us / 1000); }
#else
    #include <unistd.h>
    #include <sys/socket.h>
    #include <netinet/in.h>
    #include <arpa/inet.h>
    #define close_socket(s)  close(s)
#endif

#include <pthread.h>

/* ─── Configuration ─────────────────────────── */
#define DEFAULT_IP     "127.0.0.1"
#define DEFAULT_PORT   8080
#define BUF_SIZE       1024
#define MAX_HOLDINGS   16
#define CLIENT_FUNDS   10000.0   /* fonds de départ du client */

/* ─── Portefeuille ──────────────────────────── */
typedef struct {
    char   ticker[8];
    int    qty;
    double avg_price;   /* prix moyen d'achat, purement informatif */
} Holding;

static Holding portfolio[MAX_HOLDINGS];
static int     nb_holdings = 0;
static double  funds       = CLIENT_FUNDS;

static pthread_mutex_t portfolio_mutex = PTHREAD_MUTEX_INITIALIZER;

/* Retrouve ou crée une entrée dans le portefeuille */
static int find_or_add_holding(const char *ticker) {
    for (int i = 0; i < nb_holdings; i++)
        if (strcasecmp(portfolio[i].ticker, ticker) == 0) return i;
    if (nb_holdings >= MAX_HOLDINGS) return -1;
    strncpy(portfolio[nb_holdings].ticker, ticker, 7);
    portfolio[nb_holdings].ticker[7] = '\0';
    portfolio[nb_holdings].qty       = 0;
    portfolio[nb_holdings].avg_price = 0.0;
    return nb_holdings++;
}

static void show_portfolio(void) {
    pthread_mutex_lock(&portfolio_mutex);
    printf("\n=== PORTEFEUILLE ===\n");
    printf("Fonds disponibles : %.2f $\n", funds);
    int has_stocks = 0;
    for (int i = 0; i < nb_holdings; i++) {
        if (portfolio[i].qty > 0) {
            printf("  %-6s  qty:%-4d  achat moy: %.2f $\n",
                portfolio[i].ticker,
                portfolio[i].qty,
                portfolio[i].avg_price);
            has_stocks = 1;
        }
    }
    if (!has_stocks) printf("  (aucune action en portefeuille)\n");
    printf("====================\n\n");
    pthread_mutex_unlock(&portfolio_mutex);
}

/* ─── Mise à jour du portefeuille ───────────── */
/* Appelées depuis le thread de réception après confirmation serveur */

static void apply_buy(const char *ticker, int qty, double total_cost) {
    pthread_mutex_lock(&portfolio_mutex);
    int idx = find_or_add_holding(ticker);
    if (idx >= 0) {
        double old_total     = portfolio[idx].avg_price * portfolio[idx].qty;
        portfolio[idx].qty  += qty;
        portfolio[idx].avg_price =
            (portfolio[idx].qty > 0)
            ? (old_total + total_cost) / portfolio[idx].qty
            : 0.0;
        funds -= total_cost;
    }
    pthread_mutex_unlock(&portfolio_mutex);
}

static void apply_sell(const char *ticker, int qty, double total_gain) {
    pthread_mutex_lock(&portfolio_mutex);
    for (int i = 0; i < nb_holdings; i++) {
        if (strcasecmp(portfolio[i].ticker, ticker) == 0) {
            portfolio[i].qty -= qty;
            funds            += total_gain;
            break;
        }
    }
    pthread_mutex_unlock(&portfolio_mutex);
}

/* ─── Vérifications locales avant envoi ─────── */

/* Retourne 0 si OK, -1 si refus */
static int check_buy(const char *ticker, int qty) {
    /* Sans connaître le prix en temps réel, on vérifie juste que qty > 0.
       La vérification des fonds est faite après INFO ou laissée au serveur.
       Pour un contrôle strict, faire INFO <ticker> avant BUY. */
    (void)ticker;
    if (qty <= 0) {
        printf("ERREUR locale: la quantite doit etre positive.\n");
        return -1;
    }
    return 0;
}

static int check_sell(const char *ticker, int qty) {
    if (qty <= 0) {
        printf("ERREUR locale: la quantite doit etre positive.\n");
        return -1;
    }
    pthread_mutex_lock(&portfolio_mutex);
    int owned = 0;
    for (int i = 0; i < nb_holdings; i++) {
        if (strcasecmp(portfolio[i].ticker, ticker) == 0) {
            owned = portfolio[i].qty;
            break;
        }
    }
    pthread_mutex_unlock(&portfolio_mutex);

    if (owned < qty) {
        printf("REFUS LOCAL: stock insuffisant — vous possedez %d %s, vous en demandez %d.\n",
            owned, ticker, qty);
        return -1;
    }
    return 0;
}

/* ─── Variables partagées thread réception ──── */
static volatile int running = 1;

/* ─── Thread de réception ───────────────────── */
void *reception_thread(void *arg) {
    int  sock = *(int *)arg;
    char buffer[BUF_SIZE];

    while (running) {
        memset(buffer, 0, BUF_SIZE);
        int n = recv(sock, buffer, BUF_SIZE - 1, 0);

        if (n > 0) {
            buffer[n] = '\0';

            /* Affichage de la réponse */
            printf("\r%s\n> ", buffer);
            fflush(stdout);

            /* Mise à jour automatique du portefeuille si transaction confirmée */
            char   ticker[32] = {0};
            int    qty        = 0;
            double total      = 0.0;

            /* Format serveur : "ACHAT OK: 5 x AAPL = 927.50 $" */
            if (sscanf(buffer, "ACHAT OK: %d x %7s = %lf", &qty, ticker, &total) == 3) {
                apply_buy(ticker, qty, total);
                printf("  [Portefeuille mis a jour — fonds restants: %.2f $]\n", funds);
            }
            /* Format serveur : "VENTE OK: 5 x AAPL = 927.50 $" */
            else if (sscanf(buffer, "VENTE OK: %d x %7s = %lf", &qty, ticker, &total) == 3) {
                apply_sell(ticker, qty, total);
                printf("  [Portefeuille mis a jour — fonds restants: %.2f $]\n", funds);
            }

        } else if (n == 0) {
            printf("\nServeur deconnecte.\n");
            running = 0;
            break;
        } else {
            perror("Erreur reception");
            running = 0;
            break;
        }
    }
    return NULL;
}

/* ─── Aide ──────────────────────────────────── */
static void show_help(void) {
    printf(
        "\n--- Commandes disponibles ---\n"
        "  LIST                  Affiche tous les produits du broker\n"
        "  INFO <ticker>         Prix et stock d'un produit\n"
        "  BUY  <ticker> <qty>   Acheter des actions\n"
        "  SELL <ticker> <qty>   Vendre des actions\n"
        "  PORTFOLIO             Afficher votre portefeuille\n"
        "  HELP                  Afficher cette aide\n"
        "  QUIT                  Se deconnecter\n"
        "-----------------------------\n\n"
    );
}

/* ─── MAIN ──────────────────────────────────── */
int main(void) {

#ifdef _WIN32
    WSADATA wsaData;
    if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0) {
        fprintf(stderr, "Erreur initialisation Winsock\n");
        return 1;
    }
#endif

    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) { perror("socket"); return 1; }

    struct sockaddr_in server_addr;
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_port   = htons(DEFAULT_PORT);

    if (inet_pton(AF_INET, DEFAULT_IP, &server_addr.sin_addr) <= 0) {
        fprintf(stderr, "Adresse IP invalide : %s\n", DEFAULT_IP);
        close_socket(sock);
        return 1;
    }

    if (connect(sock, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) {
        perror("Connexion echouee");
        close_socket(sock);
        return 1;
    }

    printf("Connecte au broker %s:%d\n", DEFAULT_IP, DEFAULT_PORT);
    printf("Fonds initiaux : %.2f $\n", funds);

    /* Lancement du thread de réception */
    pthread_t tid;
    if (pthread_create(&tid, NULL, reception_thread, &sock) != 0) {
        perror("pthread_create");
        close_socket(sock);
        return 1;
    }
    pthread_detach(tid);

    show_help();

    char input[BUF_SIZE];

    while (running) {
        printf("> ");
        fflush(stdout);

        if (fgets(input, BUF_SIZE, stdin) == NULL) break;

        /* Supprimer le \n final */
        input[strcspn(input, "\n")] = '\0';

        /* Ignorer les lignes vides */
        if (strlen(input) == 0) continue;

        if (strcasecmp(input, "PORTFOLIO") == 0) {
            show_portfolio();                          // affiche localement
            send(sock, "PORTFOLIO\n", 10, 0);         // notifie le broker
            continue;
        }
        if (strcasecmp(input, "HELP") == 0) {
            show_help();
            continue;
        }
        if (strcasecmp(input, "QUIT") == 0 || strcasecmp(input, "exit") == 0) {
            send(sock, "QUIT\n", 5, 0);
            running = 0;
            break;
        }

        /* ── Parsing pour vérifications locales ── */
        char cmd[32]    = {0};
        char ticker[32] = {0};
        int  qty        = 0;
        sscanf(input, "%31s %31s %d", cmd, ticker, &qty);

        /* Vérification locale avant envoi */
        if (strcasecmp(cmd, "BUY") == 0) {
            if (check_buy(ticker, qty) < 0) continue;
        } else if (strcasecmp(cmd, "SELL") == 0) {
            if (check_sell(ticker, qty) < 0) continue;
        }

        /* ── Envoi de la commande au serveur ── */
        char to_send[BUF_SIZE + 1];
        snprintf(to_send, sizeof(to_send), "%s\n", input);

        if (send(sock, to_send, strlen(to_send), 0) < 0) {
            perror("Erreur envoi");
            running = 0;
            break;
        }
    }

    close_socket(sock);
#ifdef _WIN32
    WSACleanup();
#endif
    printf("Deconnexion.\n");
    return 0;
}
