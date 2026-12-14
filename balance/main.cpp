#include "Keyboard.h"
#include "Mqtt.h"
#include "SerialPort.h"
#include <chrono>
#include "balance.h"

#include <cstdio>
#include <cstring>
#include <sstream>
#include <unistd.h>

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
    Balance balance(port);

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

    int perdu = 0;
    bool active = true;
    bool panneSimulee = false;

    std::array<unsigned char, 18> trame{};
    std::array<unsigned char, 64> tampon{};
    bool lastKilogrammes = true;
    char lastTextePoids[32]{};
    char lastTexteTare[32]{};
    int valeRecu = 0;
    bool erreur = false;
    bool alarmeAffichee = false;
    int renvoi=0;
    while (true)
    {

        if (balance.lireRegistre(trame) && !erreur)
        {
            valeRecu = 0;
            unsigned char etatA = trame[1];
            unsigned char etatB = trame[2];
            unsigned char etatC = trame[3];

            // Mot A
            int decimal = etatA & 0b00000111;
            int increment = (etatA & 0b00011000) >> 3;

            // Mot B
            bool net = etatB & 0b00000001;
            bool negatif = etatB & 0b00000010;
            bool surcapacite = etatB & 0b00000100;
            bool mouvement = etatB & 0b00001000;
            bool kilogrammes = etatB & 0b00010000;

            // Mot C
            bool impression = etatC & 0b00001000;

            double poids = 0;
            double tare = 0;
            double facteur = 1;

            // Conversion du poids ASCII
            for (int i = 4; i <= 9; i++)
            {
                if (trame[i] >= '0' && trame[i] <= '9')
                {
                    poids = poids * 10 + (trame[i] - '0');
                }
            }

            // Conversion de la tare ASCII
            for (int i = 10; i <= 15; i++)
            {
                if (trame[i] >= '0' && trame[i] <= '9')
                {
                    tare = tare * 10 + (trame[i] - '0');
                }
            }

            // Position de la virgule
            switch (decimal)
            {
            case 1:
                facteur = 10.0;
                break;
            case 2:
                facteur = 1.0;
                break;
            case 3:
                facteur = 0.1;
                break;
            case 4:
                facteur = 0.01;
                break;
            case 5:
                facteur = 0.001;
                break;
            default:
                std::printf("%s%s%s%s\n  %sCode décimal %d non pris en charge.%s\n%s",
                            effacer, cyan, titre, normal, jaune, decimal, normal, touches);
                std::fflush(stdout);
                continue;
            }

            // Application des décimales
            poids *= facteur;
            tare *= facteur;

            // Application du signe
            if (negatif)
            {
                poids = -poids;
            }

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

            snprintf(textePoids, sizeof(textePoids), "%.5f", poids);
            snprintf(texteTare, sizeof(texteTare), "%.5f", tare);
            renvoi++;
            if (std::strcmp(lastTexteTare, texteTare) != 0 ||
                lastKilogrammes != kilogrammes ||
                std::strcmp(lastTextePoids, textePoids) != 0 || renvoi>=30)
            {
                renvoi=0;
                lastKilogrammes = kilogrammes;
                memcpy(lastTextePoids, textePoids, sizeof(textePoids));
                memcpy(lastTexteTare, texteTare, sizeof(texteTare));
                mqtt.envoyer("RAM/BALANCE/ETATS/unite", kilogrammes ? "kg" : "lb");
                mqtt.envoyer("RAM/BALANCE/ETATS/tare", texteTare);
                mqtt.envoyer("RAM/BALANCE/ETATS/poids", textePoids);
                mqtt.envoyer("RAM/ALARMES/ETATS/ALR_CNX_BAL", "OFF");
            }
        }
        else
        {
            valeRecu++;
        }
        if (valeRecu >= 3)
        {
            valeRecu = 0;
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
            if (mqtt.recevoir(message))
            {
                std::istringstream topic(message.topic);
                std::string reseau, domaine, categorie, capteur;
                if (!std::getline(topic, reseau, '/') ||
                    !std::getline(topic, domaine, '/') ||
                    !std::getline(topic, categorie, '/') ||
                    !std::getline(topic, capteur, '/') ||
                    topic.peek() != std::char_traits<char>::eof() ||
                    reseau != "RAM")
                    continue;

                if (domaine == "ALARMES" && categorie == "ACK" && capteur == "ALR_CNX_BAL")
                {
                    mqtt.envoyer("RAM/ALARMES/ETATS/ALR_CNX_BAL", "OFF");
                    erreur = false;
                    alarmeAffichee = false;
                    std::printf("%s%s%s%s\n  En attente d’une nouvelle pesée...\n%s",
                                effacer, cyan, titre, normal, touches);
                    std::fflush(stdout);
                }
            }
        }
        const char touche = clavier.kbhit() ? clavier.getch() : '\0';
        if (touche == 'p' || touche == 'P')
        {
            port.write("P", 1);
        }
        else if (touche == 'c' || touche == 'C')
        {
            port.write("C", 1);
        }
        else if (touche == 't' || touche == 'T')
        {
            port.write("T", 1);
        }
        else if (touche == 'z' || touche == 'Z')
        {
            port.write("Z", 1);
        }
        else if (touche == 's' || touche == 'S')
        {
            port.write("S", 1);
        }
        else if (touche == 'u' || touche == 'U')
        {
            port.write("U", 1);
        }
        else if (touche == 'x' || touche == 'X')
        {
            port.write("X", 1);
        }
        else if (touche == 'e' || touche == 'E')
        {
            erreur = true;
        }
        
    }
}
