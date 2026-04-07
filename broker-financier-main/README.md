# Broker Financier — Projet Réseau L3 MIASHS

Simulation d'un broker boursier en C utilisant des sockets TCP et des threads POSIX.

---

## Compilation

### Linux / macOS

```bash
gcc -o broker broker.c -lpthread
gcc -o client client.c -lpthread
```

### Windows (MinGW)

```bash
gcc -o broker.exe broker.c -lws2_32 -lpthread
gcc -o client.exe client.c -lws2_32 -lpthread
```

---

## Exécution

### 1. Démarrer le serveur

```bash
./broker
```

Le serveur écoute sur le port **8080**.  
Les logs sont écrits en temps réel dans `broker.log` et affichés en console.

### 2. Démarrer un ou plusieurs clients (dans des terminaux séparés)

```bash
./client
```

---

## Commandes client disponibles

| Commande              | Description                                             |
|-----------------------|---------------------------------------------------------|
| `LIST`                | Affiche tous les produits disponibles sur le marché     |
| `INFO <ticker>`       | Prix et stock d'un produit                              |
| `BUY <ticker> <qty>`  | Acheter `qty` actions du broker                         |
| `SELL <ticker> <qty>` | Vendre `qty` actions au broker                          |
| `PORTFOLIO`           | Afficher son portefeuille (fonds + actions possédées)   |
| `HELP`                | Afficher l'aide                                         |
| `QUIT`                | Se déconnecter proprement                               |

**Exemple de session :**

```
> LIST
> INFO AAPL
> BUY AAPL 5
> PORTFOLIO
> SELL AAPL 2
> PORTFOLIO
> QUIT
```

---

## Architecture

```
┌─────────────────────────────────────────────┐
│                  broker.c                   │
│                                             │
│  main() ──► accept() ──► pthread/client     │
│                                             │
│  Données partagées (protégées par mutex) :  │
│    stocks[]      — prix + quantités dispo   │
│    server_funds  — trésorerie du broker     │
│    log_fp        — fichier broker.log       │
│                                             │
│  Commandes : LIST | INFO | BUY | SELL       │
└─────────────────────────────────────────────┘
              ▲    TCP/IP    ▼
┌─────────────────────────────────────────────┐
│                  client.c                   │
│                                             │
│  Thread principal  ──► saisie + send()      │
│  Thread réception  ──► recv() + affichage   │
│                        + maj portefeuille   │
│                                             │
│  Portefeuille local (protégé par mutex) :   │
│    portfolio[]  — actions possédées         │
│    funds        — fonds disponibles         │
│                                             │
│  Contrôle avant envoi :                     │
│    SELL → refuse si stock local insuffisant │
└─────────────────────────────────────────────┘
```

---

## Gestion de la concurrence

- **broker.c** : un thread par client (`pthread_create` + `pthread_detach`).  
  Toutes les opérations sur `stocks[]` et `server_funds` sont protégées par `market_mutex`.  
  Les écritures dans `broker.log` sont protégées par `log_mutex`.  
  `fflush()` est appelé après chaque écriture de log : le fichier reste lisible même en cas de crash.

- **client.c** : un thread dédié à la réception des messages serveur.  
  Le thread de réception met à jour le portefeuille automatiquement après chaque confirmation d'achat/vente. Le portefeuille est protégé par `portfolio_mutex`.

---

## Robustesse

- Déconnexion inattendue détectée via `recv() <= 0`.
- `SIGPIPE` ignoré côté serveur (Linux) : pas de crash si un client disparaît pendant un envoi.
- `SO_REUSEADDR` activé : le port 8080 est immédiatement réutilisable après un redémarrage.
- Le broker vérifie ses stocks avant chaque vente (`BUY`).
- Le broker vérifie ses fonds avant chaque rachat (`SELL`).
- Le client vérifie son portefeuille local avant d'envoyer un ordre `SELL`.

---

## Fonctionnalités implémentées

| Fonctionnalité                                            | Statut |
|-----------------------------------------------------------|--------|
| Serveur multi-clients simultanés (pthreads)               | ✅     |
| Commandes LIST / INFO                                     | ✅     |
| Connexion / déconnexion propre                            | ✅     |
| Logs horodatés console + fichier broker.log               | ✅     |
| Flush immédiat des logs (résistant au crash)              | ✅     |
| Commandes BUY / SELL côté serveur                         | ✅     |
| Contrôle stock serveur (pas de vente à découvert)         | ✅     |
| Contrôle fonds serveur (pas de rachat sans argent)        | ✅     |
| Portefeuille client (fonds + actions, mise à jour auto)   | ✅     |
| Contrôle stock client (refus local avant envoi SELL)      | ✅     |

---

## Lien Git

> _À compléter avec l'URL du dépôt GitLab/GitHub du groupe._

```
https://github.com/<utilisateur>/<repo>
```
