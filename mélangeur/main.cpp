#include "Keyboard.h"
#include "Mqtt.h"
#include "Recettes.h"
#include "SerialPort.h"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <thread>

int main(int argc, char *argv[])
{
    if (argc != 2)
    {
        std::fprintf(stderr, "Usage : %s /dev/ttyUSB0\n", argv[0]);
        return 1;
    }

    SerialPort port;
    if (!port.open(argv[1], 9600, 'N', 8))
    {
        std::fprintf(stderr, "Erreur série sur %s : %s\n", argv[1], port.lastError());
        return 1;
    }

    Mqtt mqtt;
    if (!mqtt.connecter("172.17.15.112", 1883))
    {
        std::fputs("Erreur MQTT : connexion impossible\n", stderr);
        return 1;
    }

    if (!mqtt.abonner("RAM/ALARMES/ACK/+"))
        std::fputs("Abonnement aux acquittements d’alarme impossible\n", stderr);
    if (!mqtt.abonner("RAM/MELANGEUR/CMD/+"))
        std::fputs("Abonnement aux commandes du mélangeur impossible\n", stderr);

    const bool poidsAbonne = mqtt.abonner("RAM/BALANCE/ETATS/poids");
    const bool uniteAbonnee = mqtt.abonner("RAM/BALANCE/ETATS/unite");
    if (!poidsAbonne || !uniteAbonnee)
        std::fputs("Abonnement aux mesures de la balance impossible\n", stderr);
    mqtt.abonner("RAM/ALARMES/ETATS/ALR_CNX_BAL");
    mqtt.abonner("RAM/ASPIRATEUR/ETATS/sequence");
    mqtt.abonner("RAM/aspirateur/etats/sequence");

    Keyboard clavier;
    Recettes recettes;
    bool modeAuto = false;
    bool alarmeBalance = false;
    bool aspirationEnCours = false;
    std::string uniteBalance;
    std::string statutPublie;

    const std::array<std::string, 3> topicsMoteurs = {{
        "RAM/MELANGEUR/ETATS/motA",
        "RAM/MELANGEUR/ETATS/motB",
        "RAM/MELANGEUR/ETATS/motC"
    }};
    const std::array<std::string, 3> commandesMoteurs = {{
        "RAM/MELANGEUR/CMD/motA",
        "RAM/MELANGEUR/CMD/motB",
        "RAM/MELANGEUR/CMD/motC"
    }};
    std::array<bool, 3> moteurs{};
    std::array<bool, 3> arretsDemandes = {{true, true, true}};
    std::array<bool, 3> etatAPublier{};
    std::array<bool, 3> erreurMoteur{};

    const std::function<bool(std::size_t, bool)> commanderMoteur =
        [&](std::size_t moteur, bool marche)
    {
        const char lettre = static_cast<char>('A' + moteur);
        const char commande[] = {'<', 'M', marche ? 'M' : 'A', lettre, '>'};
        char trame[20];
        const int longueur = port.flushInput() && port.write(commande, sizeof commande)
            ? port.readUntil(trame, sizeof trame, '>', 500) : 0;
        const bool confirme = longueur >= 4 && std::memcmp(trame + longueur - 4, commande, 4) == 0;

        if (!confirme)
        {
            if (!erreurMoteur[moteur])
                std::fprintf(stderr, "Moteur %c : commande %s sans écho valide\n",
                             lettre, marche ? "ON" : "OFF");
            erreurMoteur[moteur] = true;
            return false;
        }

        moteurs[moteur] = marche;
        etatAPublier[moteur] = true;
        erreurMoteur[moteur] = false;
        std::printf("Moteur %c : %s\n", lettre, marche ? "ON" : "OFF");
        return true;
    };

    Mqtt::Message message;
    while (true)
    {
        const bool messageRecu = mqtt.recevoir(message);
        const bool arretEnAttente = arretsDemandes[0] || arretsDemandes[1] || arretsDemandes[2];
        const bool manuelAutorise = !modeAuto && !arretEnAttente && !recettes.moteurAArreter();
        if (messageRecu)
        {
            const std::string& topic = message.topic;
            const std::string& contenu = message.contenu;

            if (topic == "RAM/BALANCE/ETATS/unite")
            {
                uniteBalance = (contenu == "kg" || contenu == "lb") ? contenu : "";
                if (uniteBalance.empty())
                    recettes.perdreMesure();
            }
            else if (topic == "RAM/BALANCE/ETATS/poids" && !uniteBalance.empty() && !alarmeBalance)
            {
                const char* texte = contenu.c_str();
                char* fin = nullptr;
                const double mesure = std::strtod(texte, &fin);
                const double grammes = mesure * (uniteBalance == "kg" ? 1000.0 : 453.59237);
                if (fin != texte && fin == texte + contenu.size() && std::isfinite(grammes))
                {
                    recettes.mesurer(grammes, message.recuA);
                    std::printf("Poids balance : %.5f %s\n", mesure, uniteBalance.c_str());
                }
                else
                {
                    recettes.perdreMesure();
                }
            }
            else if (topic == "RAM/ALARMES/ETATS/ALR_CNX_BAL")
            {
                if (contenu == "ON")
                {
                    alarmeBalance = true;
                    recettes.perdreMesure();
                }
                else if (contenu == "OFF")
                {
                    alarmeBalance = false;
                }
            }
            else if (topic == "RAM/ASPIRATEUR/ETATS/sequence" || topic == "RAM/aspirateur/etats/sequence")
            {
                if (contenu == "PROCESSING")
                {
                    aspirationEnCours = true;
                    recettes.perdreMesure();
                }
                else if (contenu == "FINISHED")
                {
                    if (aspirationEnCours)
                        recettes.attendreMesure();
                    aspirationEnCours = false;
                }
            }
            else if (topic == "RAM/MELANGEUR/CMD/Mode")
            {
                if (contenu == "AUTO" && !modeAuto)
                {
                    modeAuto = true;
                    arretsDemandes.fill(true);
                }
                else if (contenu == "MANUEL" && modeAuto)
                {
                    recettes.stop();
                    modeAuto = false;
                }
            }
            else if (topic == "RAM/MELANGEUR/CMD/recette")
            {
                if (!recettes.ajouter(contenu))
                    std::fputs("Recette invalide. Exemple : 100-50-25\n", stderr);
            }
            else if (topic == "RAM/MELANGEUR/CMD/recetteGo")
            {
                if (contenu == "stop")
                    recettes.stop();
                else if (contenu == "flush")
                    recettes.flush();
                else if (contenu == "go" && modeAuto && !alarmeBalance && !aspirationEnCours)
                    recettes.go();
            }
            else if (manuelAutorise && (contenu == "ON" || contenu == "OFF"))
            {
                for (std::size_t moteur = 0; moteur < commandesMoteurs.size(); ++moteur)
                {
                    if (topic == commandesMoteurs[moteur])
                        arretsDemandes[moteur] = !commanderMoteur(moteur, contenu == "ON");
                }
            }
        }

        recettes.actualiser(modeAuto && !arretEnAttente && !alarmeBalance && !aspirationEnCours,
                            commanderMoteur);
        for (std::size_t moteur = 0; moteur < moteurs.size(); ++moteur)
        {
            if (arretsDemandes[moteur])
            {
                arretsDemandes[moteur] = !commanderMoteur(moteur, false);
                if (!arretsDemandes[moteur])
                    recettes.attendreMesure();
            }
            if (etatAPublier[moteur] &&
                mqtt.envoyer(topicsMoteurs[moteur], moteurs[moteur] ? "ON" : "OFF"))
                etatAPublier[moteur] = false;
        }

        if (recettes.statut() != statutPublie &&
            mqtt.envoyer("RAM/MELANGEUR/ETATS/recetteStatut", recettes.statut()))
        {
            statutPublie = recettes.statut();
            std::printf("Recette : %s\n", statutPublie.c_str());
        }

        const char touche = clavier.kbhit() ? clavier.getch() : '\0';
        if (touche == 'e' || touche == 'E')
        {
            char trame[20];
            if (port.flushInput() && port.write("<ME>", 4) &&
                port.readUntil(trame, sizeof trame, '>', 500) > 0)
                std::printf("%s\n", trame);
        }
        else if (manuelAutorise && !modeAuto)
        {
            const auto moteur = std::string("abcABC").find(touche);
            if (moteur != std::string::npos)
            {
                const std::size_t index = moteur % moteurs.size();
                if (!arretsDemandes[index])
                    arretsDemandes[index] = !commanderMoteur(index, !moteurs[index]);
            }
        }

        if (!messageRecu)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}
