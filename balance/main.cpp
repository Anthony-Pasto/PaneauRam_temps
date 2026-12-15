/**
 * @file main.cpp
 * @author Anthony
 * @date 2026-12-15
 * @brief Point d'entree de l'application de lecture de la balance.
 */
#include "Keyboard.h"
#include "Mqtt.h"
#include "SerialPort.h"
#include "balance.h"

#include <cctype>
#include <chrono>
#include <cstdio>
#include <string>
#include <unistd.h>

static double lireNombre(const std::array<unsigned char, 18> &trame, int debut)
{
    double nombre = 0;
    for (int i = debut; i < debut + 6; ++i)
    {
        const unsigned char chiffre = trame[i];
        if (chiffre >= '0' && chiffre <= '9')
            nombre = nombre * 10 + (chiffre - '0');
    }
    return nombre;
}

int main(int argc, char *argv[])
{
    if (argc != 2)
    {
        std::fprintf(stderr, "[BALANCE] Utilisation : %s /dev/ttyUSB0\n", argv[0]);
        return 1;
    }
    SerialPort port;
    const int debit = 9600;
    const char parite = 'E';

    if (!port.open(argv[1], debit, parite, 7))
    {
        std::fprintf(stderr, "[BALANCE] Port série %s : %s\n",
                     argv[1], port.lastError());
        return 1;
    }

    Mqtt mqtt;

    if (!mqtt.connecter("172.17.15.112", 1883))
    {
        std::puts("[BALANCE] Connexion MQTT impossible.");
        return 1;
    }

    if (!mqtt.abonner("RAM/ALARMES/ACK/+"))
    {
        std::fprintf(stderr, "[BALANCE] Abonnement aux acquittements d’alarme impossible.\n");
    }
    if (!mqtt.abonner("RAM/BALANCE/CMD/+"))
    {
        std::fprintf(stderr, "[BALANCE] Abonnement aux commandes MQTT impossible.\n");
    }

    Keyboard clavier;

    const bool terminal = isatty(STDOUT_FILENO);
    if (terminal)
        std::setvbuf(stdout, nullptr, _IOFBF, BUFSIZ);
    const char *effacer = terminal ? "\033[H\033[2J" : "";
    const char *cyan = terminal ? "\033[1;36m" : "";
    const char *vert = terminal ? "\033[1;32m" : "";
    const char *jaune = terminal ? "\033[1;33m" : "";
    const char *rouge = terminal ? "\033[1;31m" : "";
    const char *normal = terminal ? "\033[0m" : "";
    const char *titre =
        "+----------------------------------------------------------+\n"
        "  RAM / BALANCE\n"
        "+----------------------------------------------------------+\n";
    std::array<unsigned char, 18> trame{};
    auto afficher = [&](const char *etat, const char *couleur, bool mesureValide,
                        double poids, double tare)
    {
        std::printf("%s%s%s%s\n  Liaison série  %s%s%s\n",
                    effacer, cyan, titre, normal, couleur, etat, normal);

        std::printf("\n  %sPESÉE%s\n", cyan, normal);
        if (mesureValide)
        {
            const unsigned char etatB = trame[2];
            const char *unite = etatB & 0x10 ? "kg" : "lb";
            std::printf("  Poids  %10.3f %s       Tare  %10.3f %s\n", poids, unite, tare, unite);
            std::printf("  Mesure %s   |   %s%s%s\n",
                        etatB & 0x01 ? "nette" : "brute", etatB & 0x08 ? jaune : "",
                        etatB & 0x08 ? "En mouvement" : "Stable", normal);
            std::printf("  Capacité  %s%s%s\n", etatB & 0x04 ? rouge : "",
                        etatB & 0x04 ? "SURCAPACITÉ" : "Normale", normal);
        }
        else
        {
            std::puts("  Poids           —           Tare           —\n"
                      "  Mesure —\n"
                      "  Capacité  —");
        }

        std::printf("\n  %sDIAGNOSTIC SÉRIE%s\n", cyan, normal);
        if (mesureValide)
        {
            std::printf("  Code décimal : %d   Incrément : %d   Impression : %s\n",
                        trame[1] & 0x07, (trame[1] & 0x18) >> 3,
                        trame[3] & 0x08 ? "Oui" : "Non");
            std::fputs("  Dernière trame\n  ", stdout);
            for (unsigned char octet : trame)
                std::printf("%02X ", static_cast<unsigned int>(octet));
            std::putchar('\n');
        }
        else
        {
            std::puts("  Code décimal : —   Incrément : —   Impression : —\n"
                      "  Dernière trame\n"
                      "  —");
        }

        std::printf("\n  %sCOMMANDES%s\n", cyan, normal);
        std::puts("  [P] Imprimer   [S] Envoyer la pesée   [Z] Mettre à zéro\n"
                  "  [T] Tarer   [C] Effacer tare/cible   [U] Changer d’unité\n"
                  "  [X] Définir la cible   [E] Simuler une panne\n"
                  "  U et X selon la configuration de la balance.");
        std::fflush(stdout);
    };
    afficher("Attente de la première pesée", jaune, false, 0, 0);

    using Horloge = std::chrono::steady_clock;
    auto prochainAffichage = Horloge::now();
    const double facteurs[] = {10.0, 1.0, 0.1, 0.01, 0.001};
    bool dernierKilogrammes = true;
    std::string dernierPoids;
    std::string derniereTare;
    int lecturesPerdues = 0;
    bool erreur = false;
    bool alarmeAffichee = false;
    int renvoi = 0;
    while (true)
    {
        if (lireTrameBalance(port, trame) && !erreur)
        {
            lecturesPerdues = 0;
            const int decimal = trame[1] & 0x07;
            const bool negatif = trame[2] & 0x02;
            const bool kilogrammes = trame[2] & 0x10;

            const auto maintenant = Horloge::now();
            const bool rafraichir = !terminal || maintenant >= prochainAffichage;
            if (rafraichir)
                prochainAffichage = maintenant + std::chrono::milliseconds(100);

            if (decimal < 1 || decimal > 5)
            {
                if (rafraichir)
                {
                    char etat[64];
                    std::snprintf(etat, sizeof etat, "Code décimal %d non pris en charge", decimal);
                    afficher(etat, jaune, false, 0, 0);
                }
                continue;
            }

            const double facteur = facteurs[decimal - 1];
            double poids = lireNombre(trame, 4) * facteur;
            const double tare = lireNombre(trame, 10) * facteur;
            if (negatif)
                poids = -poids;

            const char *unite = kilogrammes ? "kg" : "lb";
            if (rafraichir)
                afficher("EN SERVICE", vert, true, poids, tare);

            char textePoids[32];
            char texteTare[32];

            std::snprintf(textePoids, sizeof textePoids, "%.5f", poids);
            std::snprintf(texteTare, sizeof texteTare, "%.5f", tare);
            ++renvoi;
            if (dernierPoids != textePoids || derniereTare != texteTare ||
                dernierKilogrammes != kilogrammes || renvoi >= 30)
            {
                renvoi = 0;
                dernierKilogrammes = kilogrammes;
                dernierPoids = textePoids;
                derniereTare = texteTare;
                mqtt.envoyer("RAM/BALANCE/ETATS/unite", unite);
                mqtt.envoyer("RAM/BALANCE/ETATS/tare", texteTare);
                mqtt.envoyer("RAM/BALANCE/ETATS/poids", textePoids);
                mqtt.envoyer("RAM/ALARMES/ETATS/ALR_CNX_BAL", "OFF");
            }
        }
        else
        {
            ++lecturesPerdues;
        }
        if (lecturesPerdues >= 3)
        {
            lecturesPerdues = 0;
            erreur = true;
            mqtt.envoyer("RAM/ALARMES/ETATS/ALR_CNX_BAL", "ON");
        }
        if (erreur)
        {
            if (!alarmeAffichee)
            {
                afficher("DÉFAUT DE LIAISON  |  Acquittement MQTT requis", rouge, false, 0, 0);
                alarmeAffichee = true;
            }
            Mqtt::Message message;
            if (mqtt.recevoir(message) && message.topic == "RAM/ALARMES/ACK/ALR_CNX_BAL")
            {
                mqtt.envoyer("RAM/ALARMES/ETATS/ALR_CNX_BAL", "OFF");
                erreur = false;
                alarmeAffichee = false;
                afficher("Attente d’une nouvelle pesée", jaune, false, 0, 0);
            }
        }
        const unsigned char toucheBrute = clavier.kbhit() ? clavier.getch() : '\0';
        const char touche = static_cast<char>(std::toupper(toucheBrute));
        switch (touche)
        {
        case 'P':
        case 'C':
        case 'T':
        case 'Z':
        case 'S':
        case 'U':
        case 'X':
            port.write(&touche, 1);
            break;
        case 'E':
            erreur = true;
            break;
        }
    }
}
