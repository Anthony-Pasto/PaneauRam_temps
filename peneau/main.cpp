#include "Panneau.h"
#include "Mqtt.h"
#include "Keyboard.h"
#include "PidLog.h"
#include "RunPID.h"
#include "RunMqtt.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <climits>
#include <mutex>
#include <string>
#include <unistd.h>

static void afficherEntete(bool terminal)
{
    if (terminal)
        std::fputs("\033[H\033[2J\033[1;36m", stdout);
    std::puts("+----------------------------------------------------------+\n"
              "  RAM / CONTRÔLE DES BASSINS\n"
              "+----------------------------------------------------------+");
    if (terminal)
        std::fputs("\033[0m", stdout);
}

static double bornerPourcentage(double valeur)
{
    if (valeur < 0.0)
        return 0.0;
    if (valeur > 100.0)
        return 100.0;
    return valeur;
}

static void afficherBarre(const char *titre, double valeur, double consigne)
{
    valeur = bornerPourcentage(valeur);
    consigne = bornerPourcentage(consigne);

    int remplissage = static_cast<int>((valeur / 100.0) * 20.0 + 0.5);
    int marqueConsigne = static_cast<int>((consigne / 100.0) * 20.0 + 0.5);

    std::printf("  %-12s [", titre);
    for (int i = 0; i <= 20; ++i)
    {
        if (i == marqueConsigne)
            std::putchar('|');
        if (i < 20)
            std::putchar(i < remplissage ? '=' : '.');
    }
    std::printf("]  %3.0f %%   Cible %3.0f %%\n", valeur, consigne);
}

static const std::string TOPIC_POMPE = "RAM/PANNEAU/ETATS/Pompe";

int main(int argc, char *argv[])
{
    const char *portSerie = argc > 1 ? argv[1] : "/dev/pts/2";
    int delaiReponseMs = 200;
    if (argc > 2)
    {
        char *fin = nullptr;
        const long delai = std::strtol(argv[2], &fin, 10);
        if (fin == argv[2] || *fin != '\0' || delai <= 0 || delai >= INT_MAX)
        {
            std::fprintf(stderr, "[PANNEAU] Délai série invalide : %s\n", argv[2]);
            return 1;
        }
        delaiReponseMs = static_cast<int>(delai);
    }
    RunPID::Reglages reglages;

    bool pompeEnMarche = false;

    Mqtt mqtt;
    if (!mqtt.connecter("172.17.15.112", 1883))
    {
        std::puts("[PANNEAU] Connexion MQTT impossible.");
        return 1;
    }
    if (!mqtt.abonner("RAM/+/CMD/#"))
    {
        std::fprintf(stderr, "[PANNEAU] Abonnement aux commandes MQTT impossible.\n");
    }
    if (!mqtt.abonner("RAM/ALARMES/ACK/+"))
    {
        std::fprintf(stderr, "[PANNEAU] Abonnement aux acquittements d’alarme impossible.\n");
    }
    if (!mqtt.abonner("RAM/ALARMES/ETATS/ALR_CNX_BAL") ||
        !mqtt.abonner("RAM/ALARMES/ETATS/ALR_CNX_POW"))
    {
        std::fprintf(stderr, "[PANNEAU] Abonnement aux alarmes des appareils impossible.\n");
        return 1;
    }
  

    Panel panneau(delaiReponseMs);
    if (!panneau.open(portSerie))
    {
        std::fprintf(stderr, "[PANNEAU] Port série %s : %s\n", portSerie, panneau.lastError());
        mqtt.deconnecter();
        return 1;
    }

    double ouvertureEauChaude = 0.0;
    double ouvertureEauFroide = 0.0;
    double ouvertureGrandManuelle = 0.0;
    double ouverturePetitManuelle = 0.0;
    std::mutex mutexPanneau;
    RunPID runPIDThread(panneau, mutexPanneau);
    RunMqtt runMqttThread(runPIDThread, mqtt, panneau);
    runMqttThread.configurerConsignes(reglages.consignePetit, reglages.consigneTemperature);

    auto passerEnManuel = [&]
    {
        reglages.automatique = false;
        runPIDThread.configurer(reglages);
    };
    auto fermerSorties = [&](bool arreterPompe)
    {
        std::lock_guard<std::mutex> verrou(mutexPanneau);
        const bool ok = panneau.fermerSorties(arreterPompe);
        ouvertureGrandManuelle = 0.0;
        ouverturePetitManuelle = 0.0;
        ouvertureEauChaude = 0.0;
        ouvertureEauFroide = 0.0;
        if (!ok)
            std::fprintf(stderr, "[PANNEAU] Fermeture des sorties : %s\n", panneau.lastError());
        return ok;
    };

    if (!runPIDThread.start(true))
    {
        fermerSorties(true);
        return 1;
    }

    if (!runMqttThread.start())
    {
        runPIDThread.stop();
        runPIDThread.join();
        fermerSorties(true);
        return 1;
    }

    Keyboard clavier;

    enum class Cible
    {
        NiveauGros,
        NiveauPetit,
        TempPetit
    };
    Cible cible = Cible::NiveauGros;
    enum class ValveManuelle
    {
        Grand,
        Petit,
        Chaude,
        Froide
    };
    ValveManuelle valveManuelle = ValveManuelle::Grand;
    std::string saisie;

    using Horloge = std::chrono::steady_clock;
    auto prochainAffichage = Horloge::now();
    std::string erreurPanneau;

    const bool terminal = isatty(STDOUT_FILENO);
    const char *cyan = terminal ? "\033[1;36m" : "";
    const char *vert = terminal ? "\033[1;32m" : "";
    const char *jaune = terminal ? "\033[1;33m" : "";
    const char *rouge = terminal ? "\033[1;31m" : "";
    const char *normal = terminal ? "\033[0m" : "";
    if (terminal)
    {
        // Écrire le tableau de bord en une seule fois à chaque rafraîchissement.
        std::setvbuf(stdout, nullptr, _IOFBF, BUFSIZ);
        std::fputs("\033[?25l", stdout);
    }
    afficherEntete(terminal);

    PidLog pidLog;
    if (!pidLog.isOpen())
    {
        std::printf("  %sImpossible de créer les fichiers PID CSV.%s\n", jaune, normal);
    }

    while (true)
    {

        const char touche = clavier.kbhit(100) ? clavier.getch() : '\0';
        if (touche == 'q' || touche == 'Q')
            break;

        const RunPID::Resultat resultat = runPIDThread.getResultat();
        if (resultat.arretSerie)
        {
            passerEnManuel();
            pompeEnMarche = panneau.isPumpOn();
            ouvertureGrandManuelle = 0.0;
            ouverturePetitManuelle = 0.0;
            ouvertureEauChaude = 0.0;
            ouvertureEauFroide = 0.0;
            erreurPanneau = resultat.erreur;

            if (!resultat.disponible)
            {
                afficherEntete(terminal);
                std::printf("\n  %sDÉFAUT SÉRIE%s\n  %s\n\n  [Q] Quitter\n",
                            rouge, normal, resultat.sortiesFermees
                                ? "Fermeture des sorties confirmée."
                                : "Fermeture des sorties non confirmée.");
                std::fflush(stdout);
                std::fprintf(stderr, "  Détail : %s\n",
                             resultat.erreur.c_str());
            }
            else
            {
                runPIDThread.confirmerArretSerie();
            }
            continue;
        }
        erreurPanneau.clear();
        const PanelReading &lecture = resultat.lecture;
        const bool debordement = resultat.arretDebordement;
        RunMqtt::MisesAJour valeurs;
        if (debordement)
        {
            passerEnManuel();
            pompeEnMarche = panneau.isPumpOn();
            if (resultat.fermetureAlarmeConfirmee)
            {
                ouvertureGrandManuelle = 0.0;
                ouverturePetitManuelle = 0.0;
                ouvertureEauChaude = 0.0;
                ouvertureEauFroide = 0.0;
            }
            runMqttThread.prendreMisesAJour(valeurs);
            afficherEntete(terminal);
            std::printf("\n  %sPANNEAU BLOQUÉ%s\n"
                        "  %s\n\n  [Q] Quitter\n", rouge, normal,
                        resultat.fermetureAlarmeConfirmee
                            ? "Corrigez le défaut, puis acquittez chaque alarme."
                            : "Fermeture des sorties en cours.");
            std::fflush(stdout);
            continue;
        }

        if (runMqttThread.prendreMisesAJour(valeurs) && resultat.disponible && !debordement)
        {
            const bool gros = valeurs.consigneGros.lireConsigne(reglages.consigneGros);
            const bool petit = valeurs.consignePetit.lireConsigne(reglages.consignePetit);
            const bool temperature = valeurs.consigneTemperature.lireConsigne(reglages.consigneTemperature);
            const bool hauteurMaxGRecue = valeurs.hauterMaxGB.lireConsigne(reglages.hauterMaxGB);
            const bool hauteurMaxPRecue = valeurs.hauterMaxPB.lireConsigne(reglages.hauterMaxPB);
            const bool tempsActiveAlarmeGBRecu = valeurs.tempsActiveAlarmeGB.lireConsigne(reglages.tempsActiveAlarmeGB);
            const bool tempsActiveAlarmePBRecu = valeurs.tempsActiveAlarmePB.lireConsigne(reglages.tempsActiveAlarmePB);
            const bool tempsIgnorerGBRecu = valeurs.tempsIgnorerGB.lireConsigne(reglages.tempsIgnorerGB);
            const bool tempsIgnorerPBRecu = valeurs.tempsIgnorerPB.lireConsigne(reglages.tempsIgnorerPB);

            auto commandeEst = [](const RunMqtt::ValeurRecue &valeur, const char *texte)
            {
                return valeur.recue && valeur.contenu == texte;
            };
            const bool temperatureOn = commandeEst(valeurs.temperatureActive, "ON");
            const bool temperatureOff = commandeEst(valeurs.temperatureActive, "OFF");
            if (temperatureOn || temperatureOff)
                reglages.temperatureActive = temperatureOn;
            const bool activerAuto = !reglages.automatique && commandeEst(valeurs.mode, "AUTO");
            if (commandeEst(valeurs.mode, "MANUAL") || commandeEst(valeurs.mode, "MANUEL"))
            {
                passerEnManuel();
                fermerSorties(false);
            }
            else if (activerAuto)
            {
                reglages.automatique = true;
                runPIDThread.configurer(reglages, true);
            }
            else if (gros || petit || temperature || temperatureOn || tempsIgnorerPBRecu || tempsIgnorerGBRecu || tempsActiveAlarmePBRecu || temperatureOff || hauteurMaxGRecue || hauteurMaxPRecue || tempsActiveAlarmeGBRecu)
            {
                runPIDThread.configurer(reglages);
            }
            if (gros || petit || temperature)
                runMqttThread.configurerConsignes(reglages.consignePetit, reglages.consigneTemperature);

            const bool pompeOn = commandeEst(valeurs.pompe, "ON") || commandeEst(valeurs.pompe, "1");
            const bool pompeOff = commandeEst(valeurs.pompe, "OFF") || commandeEst(valeurs.pompe, "0");
            if (pompeOn || pompeOff)
            {
                std::lock_guard<std::mutex> verrou(mutexPanneau);
                const auto etatSorties = runPIDThread.getResultat();
                if (etatSorties.arretSerie || etatSorties.arretDebordement)
                    continue;
                if (panneau.setPump(pompeOn))
                    pompeEnMarche = pompeOn;
            }

            if (!reglages.automatique)
            {
                std::lock_guard<std::mutex> verrou(mutexPanneau);
                const auto etatSorties = runPIDThread.getResultat();
                if (etatSorties.arretSerie || etatSorties.arretDebordement)
                    continue;
                auto reglerValve = [&](const RunMqtt::ValeurRecue &valeur, Valve valve, double &ouverture)
                {
                    double demande;
                    if (valeur.lireConsigne(demande) && panneau.setValve(valve, demande))
                        ouverture = demande;
                };
                reglerValve(valeurs.valveGB, Valve::LargeTank, ouvertureGrandManuelle);
                reglerValve(valeurs.valvePB, Valve::SmallTank, ouverturePetitManuelle);
                reglerValve(valeurs.valveEC, Valve::HotWater, ouvertureEauChaude);
                reglerValve(valeurs.valveEF, Valve::ColdWater, ouvertureEauFroide);

                if (commandeEst(valeurs.valveEEC, "ON") || commandeEst(valeurs.valveEEC, "OFF"))
                    panneau.setHotWater(valeurs.valveEEC.contenu == "ON");
                if (commandeEst(valeurs.valveEEF, "ON") || commandeEst(valeurs.valveEEF, "OFF"))
                    panneau.setColdWater(valeurs.valveEEF.contenu == "ON");
            }
        }

        if (touche != '\0' && !debordement && resultat.disponible)
        {
            if (!reglages.automatique && touche == '1')
            {
                valveManuelle = ValveManuelle::Grand;
            }
            else if (!reglages.automatique && touche == '2')
            {
                valveManuelle = ValveManuelle::Petit;
            }
            else if (!reglages.automatique && touche == '3')
            {
                valveManuelle = ValveManuelle::Chaude;
            }
            else if (!reglages.automatique && touche == '4')
            {
                valveManuelle = ValveManuelle::Froide;
            }
            else if (!reglages.automatique && (touche == '+' || touche == '='))
            {
                std::lock_guard<std::mutex> verrou(mutexPanneau);
                const auto etatSorties = runPIDThread.getResultat();
                if (etatSorties.arretSerie || etatSorties.arretDebordement)
                    continue;
                if (valveManuelle == ValveManuelle::Grand)
                {
                    ouvertureGrandManuelle = bornerPourcentage(ouvertureGrandManuelle + 10.0);
                    panneau.setValve(Valve::LargeTank, ouvertureGrandManuelle);
                }
                else if (valveManuelle == ValveManuelle::Petit)
                {
                    ouverturePetitManuelle = bornerPourcentage(ouverturePetitManuelle + 10.0);
                    panneau.setValve(Valve::SmallTank, ouverturePetitManuelle);
                }
                else if (valveManuelle == ValveManuelle::Chaude)
                {
                    ouvertureEauChaude = bornerPourcentage(ouvertureEauChaude + 10.0);
                    panneau.setValve(Valve::HotWater, ouvertureEauChaude);
                }
                else
                {
                    ouvertureEauFroide = bornerPourcentage(ouvertureEauFroide + 10.0);
                    panneau.setValve(Valve::ColdWater, ouvertureEauFroide);
                }
            }
            else if (!reglages.automatique && touche == '-')
            {
                std::lock_guard<std::mutex> verrou(mutexPanneau);
                const auto etatSorties = runPIDThread.getResultat();
                if (etatSorties.arretSerie || etatSorties.arretDebordement)
                    continue;
                if (valveManuelle == ValveManuelle::Grand)
                {
                    ouvertureGrandManuelle = bornerPourcentage(ouvertureGrandManuelle - 10.0);
                    panneau.setValve(Valve::LargeTank, ouvertureGrandManuelle);
                }
                else if (valveManuelle == ValveManuelle::Petit)
                {
                    ouverturePetitManuelle = bornerPourcentage(ouverturePetitManuelle - 10.0);
                    panneau.setValve(Valve::SmallTank, ouverturePetitManuelle);
                }
                else if (valveManuelle == ValveManuelle::Chaude)
                {
                    ouvertureEauChaude = bornerPourcentage(ouvertureEauChaude - 10.0);
                    panneau.setValve(Valve::HotWater, ouvertureEauChaude);
                }
                else
                {
                    ouvertureEauFroide = bornerPourcentage(ouvertureEauFroide - 10.0);
                    panneau.setValve(Valve::ColdWater, ouvertureEauFroide);
                }
            }
            else if (touche == 'g' || touche == 'G')
            {
                cible = Cible::NiveauGros;
                saisie.clear();
            }
            else if (touche == 's' || touche == 'S')
            {
                cible = Cible::NiveauPetit;
                saisie.clear();
            }
            else if (touche == 't' || touche == 'T')
            {
                reglages.temperatureActive = !reglages.temperatureActive;
                runPIDThread.configurer(reglages);
                saisie.clear();
            }
            else if (touche == 'u' || touche == 'U')
            {
                cible = Cible::TempPetit;
                saisie.clear();
            }
            else if (touche >= '0' && touche <= '9')
            {
                if (saisie.size() < 3)
                    saisie += touche;
            }
            else if (touche == 127 || touche == '\b')
            {
                if (!saisie.empty())
                    saisie.pop_back();
            }
            else if (touche == '\r' || touche == '\n')
            {
                if (!saisie.empty())
                {
                    int valeur = std::stoi(saisie);
                    if (valeur < 0)
                        valeur = 0;
                    if (valeur > 100)
                        valeur = 100;

                    switch (cible)
                    {
                    case Cible::NiveauGros:
                        reglages.consigneGros = valeur;
                        break;
                    case Cible::NiveauPetit:
                        reglages.consignePetit = valeur;
                        break;
                    case Cible::TempPetit:
                        reglages.consigneTemperature = valeur;
                        break;
                    }

                    runPIDThread.configurer(reglages);
                    runMqttThread.configurerConsignes(reglages.consignePetit, reglages.consigneTemperature);
                    saisie.clear();
                }
            }
            else if (touche == 'a' || touche == 'A')
            {
                reglages.automatique = true;
                runPIDThread.configurer(reglages, true);
            }
            else if (touche == 'm' || touche == 'M')
            {
                passerEnManuel();
                fermerSorties(false);
            }
            else if (touche == 'p' || touche == 'P')
            {
                pompeEnMarche = !pompeEnMarche;
                {
                    std::lock_guard<std::mutex> verrou(mutexPanneau);
                    const auto etatSorties = runPIDThread.getResultat();
                    if (etatSorties.arretSerie || etatSorties.arretDebordement)
                        continue;
                    panneau.setPump(pompeEnMarche);
                }
                mqtt.envoyer(TOPIC_POMPE, pompeEnMarche ? 1.0 : 0.0);
            }
            else if (touche == 'o' || touche == 'O')
            {
                passerEnManuel();
                pompeEnMarche = false;
                fermerSorties(true);
                mqtt.envoyer(TOPIC_POMPE, 0.0);
            }
            else if (touche == 'l' || touche == 'L')
            {
                // Ouverture manuelle des valves
                passerEnManuel();
                double ouverture = 0.0;
                afficherEntete(terminal);
                std::fputs("\n  Vanne du gros bassin\n  Ouverture (0 à 100 %) : ", stdout);
                std::fflush(stdout);
                if (scanf("%lf", &ouverture) == 1)
                {
                    ouverture = bornerPourcentage(ouverture);
                    std::lock_guard<std::mutex> verrou(mutexPanneau);
                    const auto etatSorties = runPIDThread.getResultat();
                    if (etatSorties.arretSerie || etatSorties.arretDebordement)
                        continue;
                    panneau.setValve(Valve::LargeTank, ouverture);
                    ouvertureGrandManuelle = ouverture;
                }
                std::fputs("\n  [Entrée] Revenir au tableau de bord", stdout);
                std::fflush(stdout);
                getchar(); // Pour consommer le '\n' restant
                getchar();
            }
            else if (touche == 'j' || touche == 'J')
            {
                // Ouverture manuelle des valves
                passerEnManuel();
                double ouverture = 0.0;
                afficherEntete(terminal);
                std::fputs("\n  Vanne du petit bassin\n  Ouverture (0 à 100 %) : ", stdout);
                std::fflush(stdout);
                if (scanf("%lf", &ouverture) == 1)
                {
                    ouverture = bornerPourcentage(ouverture);
                    std::lock_guard<std::mutex> verrou(mutexPanneau);
                    const auto etatSorties = runPIDThread.getResultat();
                    if (etatSorties.arretSerie || etatSorties.arretDebordement)
                        continue;
                    panneau.setValve(Valve::SmallTank, ouverture);
                    ouverturePetitManuelle = ouverture;
                }
                std::fputs("\n  [Entrée] Revenir au tableau de bord", stdout);
                std::fflush(stdout);
                getchar(); // Pour consommer le '\n' restant
                getchar();
            }
            else if (!reglages.automatique && (touche == 'h' || touche == 'H'))
            {
                std::lock_guard<std::mutex> verrou(mutexPanneau);
                const auto etatSorties = runPIDThread.getResultat();
                if (etatSorties.arretSerie || etatSorties.arretDebordement)
                    continue;
                valveManuelle = ValveManuelle::Chaude;
                ouvertureEauChaude = (ouvertureEauChaude > 0.0) ? 0.0 : 100.0;
                panneau.setValve(Valve::HotWater, ouvertureEauChaude);
                panneau.setHotWater(ouvertureEauChaude > 0.0);
            }
            else if (!reglages.automatique && (touche == 'f' || touche == 'F'))
            {
                std::lock_guard<std::mutex> verrou(mutexPanneau);
                const auto etatSorties = runPIDThread.getResultat();
                if (etatSorties.arretSerie || etatSorties.arretDebordement)
                    continue;
                valveManuelle = ValveManuelle::Froide;
                ouvertureEauFroide = (ouvertureEauFroide > 0.0) ? 0.0 : 100.0;
                panneau.setValve(Valve::ColdWater, ouvertureEauFroide);
                panneau.setColdWater(ouvertureEauFroide > 0.0);
            }
        }

        const auto maintenant = Horloge::now();
        if (maintenant < prochainAffichage)
            continue;
        prochainAffichage = maintenant + std::chrono::milliseconds(100);
#
        if (!resultat.disponible)
        {
            afficherEntete(terminal);
            std::puts("\n  En attente de la première lecture du panneau...\n\n  [Q] Quitter");
            std::fflush(stdout);
            continue;
        }

        const double ouvertureGros = reglages.automatique ? resultat.ouvertureGros : ouvertureGrandManuelle;
        const double ouverturePetit = reglages.automatique ? resultat.ouverturePetit : ouverturePetitManuelle;
        if (reglages.automatique)
        {
            ouvertureEauChaude = resultat.ouvertureChaude;
            ouvertureEauFroide = resultat.ouvertureFroide;
        }
        pidLog.enregistrer(
            lecture.niveauGrosBassin,
            reglages.consigneGros,
            lecture.niveauPetitBassin,
            reglages.consignePetit,
            lecture.temperaturePetitBassin,
            reglages.consigneTemperature,
            ouvertureGros,
            ouverturePetit,
            ouvertureEauChaude,
            ouvertureEauFroide,
            resultat.gros.p, resultat.gros.i, resultat.gros.d,
            resultat.petit.p, resultat.petit.i, resultat.petit.d,
            resultat.temperature.p, resultat.temperature.i, resultat.temperature.d);

        afficherEntete(terminal);
        std::printf("  Mode  %s%-11s%s    Pompe  %s%s%s\n",
                    reglages.automatique ? vert : jaune,
                    reglages.automatique ? "AUTOMATIQUE" : "MANUEL", normal,
                    pompeEnMarche ? vert : "",
                    pompeEnMarche ? "EN MARCHE" : "ARRÊTÉE", normal);
        std::printf("  Régulation de température  %s%-8s%s   Débordement  %sNORMAL%s\n",
                    reglages.temperatureActive ? vert : "",
                    reglages.temperatureActive ? "ACTIVE" : "INACTIVE", normal, vert, normal);

        std::printf("\n  %sNIVEAUX DES BASSINS%s\n", cyan, normal);
        afficherBarre("Gros bassin", lecture.niveauGrosBassin, reglages.consigneGros);
        afficherBarre("Petit bassin", lecture.niveauPetitBassin, reglages.consignePetit);
        std::printf("  Ouverture des vannes   Gros %3.0f %%   Petit %3.0f %%\n",
                    ouvertureGros, ouverturePetit);

        std::printf("\n  %sTEMPÉRATURE DU PETIT BASSIN%s\n", cyan, normal);
        std::printf("  Mesure %3.0f °C   Cible %3.0f °C\n",
                    lecture.temperaturePetitBassin, reglages.consigneTemperature);
        std::printf("  Vannes   Eau chaude %3.0f %%   Eau froide %3.0f %%\n",
                    ouvertureEauChaude, ouvertureEauFroide);

        std::printf("\n  %sCOMMANDES%s\n", cyan, normal);
        const char *nomCible = "Niveau gros bassin";
        if (cible == Cible::NiveauPetit)
            nomCible = "Niveau petit bassin";
        if (cible == Cible::TempPetit)
            nomCible = "Temp. petit bassin";
        std::printf("  Consigne [%s]   Saisie [%s]\n",
                    nomCible, saisie.empty() ? "—" : saisie.c_str());

        const char *nomValve = "GROS";
        if (valveManuelle == ValveManuelle::Petit)
            nomValve = "PETIT";
        if (valveManuelle == ValveManuelle::Chaude)
            nomValve = "EAU CHAUDE";
        if (valveManuelle == ValveManuelle::Froide)
            nomValve = "EAU FROIDE";

        std::printf("  Vanne sélectionnée [%s]\n", nomValve);
        std::puts("  [G/S] Niveaux   [U] Température   [Entrée] Appliquer\n"
                  "  [A/M] Auto/Manuel   [P] Pompe   [T] Régulation\n"
                  "  [1] Gros  [2] Petit  [3] Chaude  [4] Froide  [+/-] Pas de 10 %\n"
                  "  [L/J] Saisir une ouverture   [H/F] Eau chaude/froide\n"
                  "  [O] Arrêt complet   [Q] Quitter");
        std::fflush(stdout);
    }

    runMqttThread.stop();
    runPIDThread.stop();
    runMqttThread.join();
    runPIDThread.join();
    const bool sortiesFermees = fermerSorties(true);
    mqtt.envoyer(TOPIC_POMPE, 0.0);
    panneau.close();
    mqtt.deconnecter();

    if (terminal)
        std::fputs("\033[?25h", stdout);
    std::fflush(stdout);
    if (!erreurPanneau.empty())
        std::fprintf(stderr, "[PANNEAU] Défaut série sur %s : %s\n", portSerie, erreurPanneau.c_str());
    return erreurPanneau.empty() && sortiesFermees ? 0 : 1;
}
