#include "Keyboard.h"
#include "Mqtt.h"
#include "PowerMeter.h"
#include "SerialPort.h"
#include <chrono>
#include <thread>

#include <cstdio>
#include <sstream>
#include <unistd.h>

int main(int argc, char *argv[])
{
    if (argc != 2)
    {
        std::fprintf(stderr, "[COMPTEUR] Utilisation : %s /dev/ttyUSB0\n", argv[0]);
        return 1;
    }

    SerialPort port;

    const int debit = 9600;
    const char parite = 'N';

    if (!port.open(argv[1], debit, parite))
    {
        std::fprintf(stderr, "[COMPTEUR] Port série %s : %s\n",
                     argv[1], port.lastError());
        return 1;
    }

    Mqtt mqtt;

    if (!mqtt.connecter("172.17.15.112", 1883))
    {
        std::puts("[COMPTEUR] Connexion MQTT impossible.");
        return 1;
    }

    if (!mqtt.abonner("RAM/ALARMES/ACK/+"))
    {
        std::fprintf(stderr, "[COMPTEUR] Abonnement aux acquittements d’alarme impossible.\n");
    }

    PowerMeter compte(port);
    Keyboard clavier;
    int perdu = 0;
    bool active = true;
    bool panneSimulee = false;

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
        "  RAM / COMPTEUR ÉLECTRIQUE\n"
        "+----------------------------------------------------------+\n";
    const char *touches = "\n  [P] Simuler ou arrêter la panne Modbus\n";
    std::printf("%s%s%s%s\n  En attente du premier relevé...\n%s",
                effacer, cyan, titre, normal, touches);
    std::fflush(stdout);

    while (true)
    {
        const char touche = clavier.kbhit() ? clavier.getch() : '\0';
        if (touche == 'p' || touche == 'P')
        {
            panneSimulee = !panneSimulee;
            if (panneSimulee)
                mqtt.envoyer("RAM/ALARMES/ETATS/ALR_CNX_POW", "ON");
        }

        PowerMeterReading lecture;
        if (!panneSimulee)
        {
            compte.update();
            lecture = compte.getReading();

            if (lecture.connexion && active)
            {
                perdu = 0;
                mqtt.envoyer("RAM/POWERMETER/ETATS/Van", lecture.VAN);
                mqtt.envoyer("RAM/POWERMETER/ETATS/Ia", lecture.IA);
                mqtt.envoyer("RAM/POWERMETER/ETATS/Vbn", lecture.VBN);
                mqtt.envoyer("RAM/POWERMETER/ETATS/Vab", lecture.VAB);
                mqtt.envoyer("RAM/POWERMETER/ETATS/Ib", lecture.IB);
                mqtt.envoyer("RAM/POWERMETER/ETATS/KW", lecture.KW);
                mqtt.envoyer("RAM/POWERMETER/ETATS/FP", lecture.FP * 100.0);
                mqtt.envoyer("RAM/POWERMETER/ETATS/KWh", lecture.KWh);
                mqtt.envoyer("RAM/ALARMES/ETATS/ALR_CNX_POW", "OFF");
            }
            else
            {
                ++perdu;
            }
        }

        if (!panneSimulee || touche == 'p' || touche == 'P')
        {
            std::printf("%s%s%s%s\n", effacer, cyan, titre, normal);
            if (panneSimulee)
            {
                std::printf("  %sPANNE MODBUS SIMULÉE%s\n", jaune, normal);
            }
            else if (!active)
            {
                std::printf("  %sDÉFAUT MODBUS%s\n"
                            "  En attente d’un acquittement MQTT.\n", rouge, normal);
            }
            else if (!lecture.connexion)
            {
                std::printf("  %sRelevé Modbus incomplet ou invalide.%s\n", jaune, normal);
            }
            else
            {
                std::printf("  Liaison Modbus  %sEN SERVICE%s\n", vert, normal);
                std::printf("\n  %sTENSIONS ET COURANTS%s\n", cyan, normal);
                std::printf("  A-N %9.2f V       A %9.2f A\n", lecture.VAN, lecture.IA);
                std::printf("  B-N %9.2f V       B %9.2f A\n", lecture.VBN, lecture.IB);
                std::printf("  A-B %9.2f V\n", lecture.VAB);
                std::printf("\n  %sPUISSANCE ET ÉNERGIE%s\n", cyan, normal);
                std::printf("  Puissance active   %9.2f kW\n"
                            "  Facteur de puissance %7.2f %%\n"
                            "  Énergie            %9.2f kWh\n",
                            lecture.KW, lecture.FP * 100.0, lecture.KWh);
            }
            std::fputs(touches, stdout);
            std::fflush(stdout);
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        if (perdu >= 3)
        {
            perdu = 0;
            active = false;
            mqtt.envoyer("RAM/ALARMES/ETATS/ALR_CNX_POW", "ON");
        }
        if (!active)
        {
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

                if (domaine == "ALARMES" && categorie == "ACK" && capteur == "ALR_CNX_POW")
                {
                    mqtt.envoyer("RAM/ALARMES/ETATS/ALR_CNX_POW", "OFF");
                    active = true;
                }
            }
        }
    }
}
