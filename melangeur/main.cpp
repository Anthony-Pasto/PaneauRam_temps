#include "Keyboard.h"
#include "Mqtt.h"
#include "Recettes.h"
#include "SerialPort.h"

#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <unistd.h>

int main(int argc, char *argv[])
{
    if (argc != 2)
    {
        std::fprintf(stderr, "[MÉLANGEUR] Utilisation : %s /dev/ttyUSB0\n", argv[0]);
        return 1;
    }

    SerialPort port;
    if (!port.open(argv[1], 9600, 'N', 8))
    {
        std::fprintf(stderr, "[MÉLANGEUR] Port série %s : %s\n", argv[1], port.lastError());
        return 1;
    }

    Mqtt mqtt;
    if (!mqtt.connecter("172.17.15.112", 1883))
    {
        std::fputs("[MÉLANGEUR] Connexion MQTT impossible.\n", stderr);
        return 1;
    }

    if (!mqtt.abonner("RAM/ALARMES/ACK/+"))
        std::fputs("[MÉLANGEUR] Abonnement aux acquittements d’alarme impossible.\n", stderr);
    if (!mqtt.abonner("RAM/MELANGEUR/CMD/+"))
        std::fputs("[MÉLANGEUR] Abonnement aux commandes MQTT impossible.\n", stderr);

    const bool poidsAbonne = mqtt.abonner("RAM/BALANCE/ETATS/poids");
    const bool uniteAbonnee = mqtt.abonner("RAM/BALANCE/ETATS/unite");
    if (!poidsAbonne || !uniteAbonnee)
        std::fputs("[MÉLANGEUR] Abonnement aux mesures de la balance impossible.\n", stderr);
    mqtt.abonner("RAM/ALARMES/ETATS/ALR_CNX_BAL");
    mqtt.abonner("RAM/ASPIRATEUR/ETATS/sequence");
    mqtt.abonner("RAM/aspirateur/etats/sequence");

    Keyboard clavier;
    Recettes recettes;
    const bool terminal = isatty(STDOUT_FILENO);
    const char *cyan = terminal ? "\033[1;36m" : "";
    const char *vert = terminal ? "\033[1;32m" : "";
    const char *jaune = terminal ? "\033[1;33m" : "";
    const char *normal = terminal ? "\033[0m" : "";
    std::printf("%s+----------------------------------------------------------+\n"
                "  RAM / MÉLANGEUR\n"
                "+----------------------------------------------------------+%s\n\n"
                "  [A/B/C] Basculer un moteur en mode manuel\n"
                "  [E] Tester la liaison série\n\n"
                "  %sJOURNAL%s\n"
                "  [MODE]     Manuel\n", cyan, normal, cyan, normal);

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
    struct EtatMoteur
    {
        bool enMarche = false;
        bool arretDemande = true;
        bool etatAPublier = false;
        bool erreur = false;
    };
    std::array<EtatMoteur, 3> moteurs{};

    const std::function<bool(std::size_t, bool)> commanderMoteur =
        [&](std::size_t index, bool marche)
    {
        EtatMoteur &moteur = moteurs[index];
        const char lettre = static_cast<char>('A' + index);
        const char commande[] = {'<', 'M', marche ? 'M' : 'A', lettre, '>'};
        char trame[20];
        const int longueur = port.flushInput() && port.write(commande, sizeof commande)
            ? port.readUntil(trame, sizeof trame, '>', 500) : 0;
        const bool confirme = longueur >= 4 && std::memcmp(trame + longueur - 4, commande, 4) == 0;

        if (!confirme)
        {
            if (!moteur.erreur)
                std::fprintf(stderr, "  [MOTEUR %c] Commande %s sans écho valide\n",
                             lettre, marche ? "ON" : "OFF");
            moteur.erreur = true;
            return false;
        }

        moteur.enMarche = marche;
        moteur.etatAPublier = true;
        moteur.erreur = false;
        std::printf("  [MOTEUR %c] %s%s%s\n",
                    lettre, marche ? vert : "", marche ? "En marche" : "Arrêté", normal);
        return true;
    };

    Mqtt::Message message;
    while (true)
    {
        const bool messageRecu = mqtt.recevoir(message);
        const bool arretEnAttente = moteurs[0].arretDemande || moteurs[1].arretDemande ||
                                   moteurs[2].arretDemande;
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
                    std::printf("  [BALANCE]  %10.5f %s\n", mesure, uniteBalance.c_str());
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
                    if (!alarmeBalance)
                        std::printf("  [BALANCE]  %sDéfaut de liaison%s\n", jaune, normal);
                    alarmeBalance = true;
                    recettes.perdreMesure();
                }
                else if (contenu == "OFF")
                {
                    if (alarmeBalance)
                        std::printf("  [BALANCE]  %sLiaison rétablie%s\n", vert, normal);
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
                    for (EtatMoteur &moteur : moteurs)
                        moteur.arretDemande = true;
                    std::printf("  [MODE]     %sAutomatique%s\n", vert, normal);
                }
                else if (contenu == "MANUEL" && modeAuto)
                {
                    recettes.stop();
                    modeAuto = false;
                    std::puts("  [MODE]     Manuel");
                }
            }
            else if (topic == "RAM/MELANGEUR/CMD/recette")
            {
                if (!recettes.ajouter(contenu))
                    std::fputs("  [RECETTE]  Format invalide. Saisir les trois poids comme dans 100-50-25.\n", stderr);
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
                for (std::size_t i = 0; i < moteurs.size(); ++i)
                {
                    if (topic == commandesMoteurs[i])
                        moteurs[i].arretDemande = !commanderMoteur(i, contenu == "ON");
                }
            }
        }

        recettes.actualiser(modeAuto && !arretEnAttente && !alarmeBalance && !aspirationEnCours,
                            commanderMoteur);
        for (std::size_t i = 0; i < moteurs.size(); ++i)
        {
            EtatMoteur &moteur = moteurs[i];
            if (moteur.arretDemande)
            {
                moteur.arretDemande = !commanderMoteur(i, false);
                if (!moteur.arretDemande)
                    recettes.attendreMesure();
            }
            if (moteur.etatAPublier &&
                mqtt.envoyer(topicsMoteurs[i], moteur.enMarche ? "ON" : "OFF"))
                moteur.etatAPublier = false;
        }

        if (recettes.statut() != statutPublie &&
            mqtt.envoyer("RAM/MELANGEUR/ETATS/recetteStatut", recettes.statut()))
        {
            statutPublie = recettes.statut();
            std::printf("  [RECETTE]  %s\n", statutPublie.c_str());
        }

        const unsigned char toucheBrute = clavier.kbhit() ? clavier.getch() : '\0';
        const int touche = std::toupper(toucheBrute);
        if (touche == 'E')
        {
            char trame[20];
            if (port.flushInput() && port.write("<ME>", 4) &&
                port.readUntil(trame, sizeof trame, '>', 500) > 0)
                std::printf("  [SÉRIE]    %s\n", trame);
        }
        else if (manuelAutorise && !modeAuto && touche >= 'A' && touche <= 'C')
        {
            const std::size_t index = touche - 'A';
            EtatMoteur &moteur = moteurs[index];
            if (!moteur.arretDemande)
                moteur.arretDemande = !commanderMoteur(index, !moteur.enMarche);
        }

        if (!messageRecu)
            usleep(10 * 1000);
    }
}
