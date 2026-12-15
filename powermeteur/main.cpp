/**
 * @file main.cpp
 * @author Anthony
 * @date 2026-12-15
 * @brief Point d'entree de l'application de lecture du compteur electrique.
 */
#include "Keyboard.h"
#include "Mqtt.h"
#include "PowerMeter.h"
#include "SerialPort.h"

#include <chrono>
#include <cstdio>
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

    Keyboard clavier;
    int perdu = 0;
    bool active = true;
    bool panneSimulee = false;
    bool demarrage = true;
    using Horloge = std::chrono::steady_clock;
    const auto finDemarrage = Horloge::now() + std::chrono::seconds(5);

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
    auto afficher = [&](const PowerMeterReading &lecture)
    {
        const char *etat = "EN SERVICE";
        const char *couleur = vert;
        const char *detail = "";
        if (demarrage)
        {
            etat = "CONNEXION EN COURS";
            couleur = jaune;
            detail = "En attente du premier relevé Modbus.";
        }
        else if (panneSimulee)
        {
            etat = "PANNE SIMULÉE";
            couleur = jaune;
        }
        else if (!active)
        {
            etat = "DÉFAUT MODBUS";
            couleur = rouge;
            detail = "En attente d’un acquittement MQTT.";
        }
        else if (!lecture.connexion)
        {
            etat = "RELEVÉ INVALIDE";
            couleur = jaune;
            detail = "Nouvelle lecture en cours.";
        }

        std::printf("%s%s%s%s\n  Liaison Modbus  %s%s%s\n  %s\n",
                    effacer, cyan, titre, normal, couleur, etat, normal, detail);

        const bool mesuresDisponibles = !panneSimulee && active && lecture.connexion;
        std::printf("\n  %sTENSIONS ET COURANTS%s\n", cyan, normal);
        if (mesuresDisponibles)
        {
            std::printf("  A–Neutre %9.2f V      Courant A %9.2f A\n", lecture.VAN, lecture.IA);
            std::printf("  B–Neutre %9.2f V      Courant B %9.2f A\n", lecture.VBN, lecture.IB);
            std::printf("  A–B      %9.2f V\n", lecture.VAB);
        }
        else
        {
            std::puts("  A–Neutre         — V      Courant A         — A\n"
                      "  B–Neutre         — V      Courant B         — A\n"
                      "  A–B              — V");
        }

        std::printf("\n  %sPUISSANCE ET ÉNERGIE%s\n", cyan, normal);
        if (mesuresDisponibles)
        {
            std::printf("  Puissance active      %9.2f kW\n"
                        "  Facteur de puissance  %9.2f %%\n"
                        "  Énergie cumulée       %9.2f kWh\n",
                        lecture.KW, lecture.FP * 100.0, lecture.KWh);
        }
        else
        {
            std::puts("  Puissance active              — kW\n"
                      "  Facteur de puissance          — %\n"
                      "  Énergie cumulée               — kWh");
        }

        std::printf("\n  %sCOMMANDES%s\n", cyan, normal);
        std::puts(demarrage ? "  [P] Test disponible après le démarrage"
                            : "  [P] Simuler une panne Modbus / reprendre les lectures");
        std::fflush(stdout);
    };
    afficher(PowerMeterReading{});

    while (true)
    {
        const char touche = clavier.kbhit() ? clavier.getch() : '\0';
        const bool basculerPanne = !demarrage && (touche == 'p' || touche == 'P');
        if (basculerPanne)
        {
            panneSimulee = !panneSimulee;
            if (panneSimulee)
                mqtt.envoyer("RAM/ALARMES/ETATS/ALR_CNX_POW", "ON");
        }

        PowerMeterReading lecture;
        if (!panneSimulee)
        {
            lecture = lireCompteur(port);

            if (lecture.connexion && active)
            {
                demarrage = false;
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

        if (Horloge::now() >= finDemarrage)
            demarrage = false;

        if (!demarrage && perdu >= 3)
        {
            perdu = 0;
            active = false;
            mqtt.envoyer("RAM/ALARMES/ETATS/ALR_CNX_POW", "ON");
        }

        if (!panneSimulee || basculerPanne)
            afficher(lecture);

        usleep(200 * 1000);
        if (!active)
        {
            Mqtt::Message message;
            if (mqtt.recevoir(message) && message.topic == "RAM/ALARMES/ACK/ALR_CNX_POW")
            {
                mqtt.envoyer("RAM/ALARMES/ETATS/ALR_CNX_POW", "OFF");
                active = true;
            }
        }
    }
}
