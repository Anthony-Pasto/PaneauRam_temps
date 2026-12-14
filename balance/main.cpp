#include "Keyboard.h"
#include "Mqtt.h"
#include "SerialPort.h"
#include "balance.h"

#include <cctype>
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
    const char *jaune = terminal ? "\033[1;33m" : "";
    const char *rouge = terminal ? "\033[1;31m" : "";
    const char *normal = terminal ? "\033[0m" : "";
    const char *titre =
        "+----------------------------------------------------------+\n"
        "  RAM / BALANCE\n"
        "+----------------------------------------------------------+\n";
    const char *touches = "\n  [P C T Z S U X] Commandes série   [E] Simuler une panne\n";
    std::printf("%s%s%s%s\n  En attente de la première pesée...\n%s",
                effacer, cyan, titre, normal, touches);
    std::fflush(stdout);

    std::array<unsigned char, 18> trame{};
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
            const int increment = (trame[1] & 0x18) >> 3;
            const bool net = trame[2] & 0x01;
            const bool negatif = trame[2] & 0x02;
            const bool surcapacite = trame[2] & 0x04;
            const bool mouvement = trame[2] & 0x08;
            const bool kilogrammes = trame[2] & 0x10;
            const bool impression = trame[3] & 0x08;

            if (decimal < 1 || decimal > 5)
            {
                std::printf("%s%s%s%s\n  %sCode décimal %d non pris en charge.%s\n%s",
                            effacer, cyan, titre, normal, jaune, decimal, normal, touches);
                std::fflush(stdout);
                continue;
            }

            const double facteur = facteurs[decimal - 1];
            double poids = lireNombre(trame, 4) * facteur;
            const double tare = lireNombre(trame, 10) * facteur;
            if (negatif)
                poids = -poids;

            const char *unite = kilogrammes ? "kg" : "lb";
            std::printf("%s%s%s%s\n", effacer, cyan, titre, normal);
            std::printf("  Poids  %s%10.3f %s%s       Tare  %10.3f %s\n",
                        cyan, poids, unite, normal, tare, unite);
            std::printf("  Mesure %s   |   %s%s%s\n",
                        net ? "nette" : "brute", mouvement ? jaune : "",
                        mouvement ? "En mouvement" : "Stable", normal);
            if (surcapacite)
                std::printf("  %sSURCAPACITÉ%s\n", rouge, normal);
            std::printf("\n  %sDIAGNOSTIC SÉRIE%s\n", cyan, normal);
            std::printf("  Code décimal : %d   Incrément : %d   Impression : %s\n",
                        decimal, increment, impression ? "Oui" : "Non");
            std::fputs("  Dernière trame\n  ", stdout);
            for (unsigned char octet : trame)
                std::printf("%02X ", static_cast<unsigned int>(octet));
            std::printf("\n%s", touches);
            std::fflush(stdout);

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
                std::printf("%s%s%s%s\n  %sDÉFAUT DE LIAISON%s\n"
                            "  En attente d’un acquittement MQTT.\n%s",
                            effacer, cyan, titre, normal, rouge, normal, touches);
                std::fflush(stdout);
                alarmeAffichee = true;
            }
            Mqtt::Message message;
            if (mqtt.recevoir(message) && message.topic == "RAM/ALARMES/ACK/ALR_CNX_BAL")
            {
                mqtt.envoyer("RAM/ALARMES/ETATS/ALR_CNX_BAL", "OFF");
                erreur = false;
                alarmeAffichee = false;
                std::printf("%s%s%s%s\n  En attente d’une nouvelle pesée...\n%s",
                            effacer, cyan, titre, normal, touches);
                std::fflush(stdout);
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
