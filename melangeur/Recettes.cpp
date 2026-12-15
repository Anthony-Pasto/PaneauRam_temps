/**
 * @file Recettes.cpp
 * @author Anthony
 * @date 2026-12-15
 * @brief Implemente le chargement et le suivi des recettes du melangeur.
 */
#include "Recettes.h"

#include <cstdio>
#include <sstream>

namespace
{
    constexpr int avanceArretAGrammes = 50;
    constexpr std::chrono::milliseconds delaiPoidsStable(500);
}

bool Recettes::ajouter(const std::string& texte)
{
    Quantites quantites;
    std::istringstream valeurs(texte);
    for (std::size_t i = 0; i < quantites.size(); ++i)
    {
        if (i > 0 && valeurs.get() != '-')
            return false;
        if (!(valeurs >> quantites[i]) || quantites[i] < 0)
            return false;
    }
    valeurs >> std::ws;
    if (!valeurs.eof())
        return false;

    file.push(quantites);
    return true;
}

void Recettes::go()
{
    if (etat == Etat::EnAttente && !file.empty())
    {
        recette = file.front();
        file.pop();
        ingredient = 0;
        referencePrise = false;
        ingredientTermine = false;
        dernierMessage.clear();
        etat = Etat::EnCours;
    }
    else if (etat == Etat::EnPause && !arretDemande)
    {
        etat = Etat::EnCours;
    }
}

void Recettes::stop()
{
    if (etat == Etat::EnCours)
    {
        etat = Etat::EnPause;
        arretDemande = moteurActif;
    }
}

void Recettes::flush()
{
    if (etat != Etat::EnAttente)
    {
        etat = Etat::AAbandonner;
        arretDemande = moteurActif;
    }
}

void Recettes::mesurer(double grammes, Horloge::time_point recuA)
{
    if (recuA < mesureDepuis)
        return;
    if (!poidsValide || grammes != poids)
        debutPoidsStable = recuA;
    poids = grammes;
    derniereMesure = recuA;
    poidsValide = true;
}

void Recettes::attendreMesure()
{
    poidsValide = false;
    mesureDepuis = Horloge::now();
}

void Recettes::perdreMesure()
{
    attendreMesure();
    stop();
}

void Recettes::actualiser(bool demarrageAutorise,
                          const std::function<bool(std::size_t, bool)>& commanderMoteur)
{
    const bool poidsRecent = poidsValide && Horloge::now() - derniereMesure < std::chrono::seconds(5);
    if (etat == Etat::EnCours && moteurActif && !arretDemande && !poidsRecent)
    {
        dernierMessage = "Recette en pause : aucune pesée récente.";
        stop();
    }
    if (etat == Etat::EnCours && moteurActif && !arretDemande &&
        poids >= poidsReference + seuilArret)
    {
        ingredientTermine = true;
        arretDemande = true;
    }

    if (arretDemande)
    {
        if (!commanderMoteur(ingredient, false))
            return;
        moteurActif = false;
        arretDemande = false;
        // La stabilisation commence avec les pesées reçues après l'arrêt.
        attendreMesure();
    }

    if (etat == Etat::AAbandonner)
    {
        etat = Etat::EnAttente;
        dernierStatut = "FLUSHED";
        return;
    }
    if (etat == Etat::EnPause)
        dernierStatut = "PAUSED";
    if (etat != Etat::EnCours)
        return;

    if (ingredientTermine)
    {
        dernierStatut = "PROCESSING";
        if (!poidsRecent || !poidsValide || derniereMesure - debutPoidsStable < delaiPoidsStable)
            return;

        char message[80];
        std::snprintf(message, sizeof message, "Moteur %c : %.1f g dosés sur %d g",
                      static_cast<char>('A' + ingredient), poids - poidsReference,
                      recette[ingredient]);
        dernierMessage = message;
        ++ingredient;
        referencePrise = false;
        ingredientTermine = false;
    }

    while (ingredient < recette.size() && recette[ingredient] == 0)
        ++ingredient;
    if (ingredient == recette.size())
    {
        if (dernierStatut == "PROCESSING")
        {
            etat = Etat::EnAttente;
            dernierStatut = "FINISHED";
        }
        else
        {
            dernierStatut = "PROCESSING";
        }
        return;
    }

    dernierStatut = "PROCESSING";
    if (!demarrageAutorise || !poidsRecent || !poidsValide)
        return;

    if (!referencePrise)
    {
        poidsReference = poids;
        referencePrise = true;
    }
    if (poids >= poidsReference + recette[ingredient])
    {
        ingredientTermine = true;
        return;
    }
    if (!moteurActif)
    {
        seuilArret = recette[ingredient];
        if (ingredient == 0 && poids < poidsReference + seuilArret - avanceArretAGrammes)
            seuilArret -= avanceArretAGrammes;

        moteurActif = true;
        if (!commanderMoteur(ingredient, true))
            stop();
    }
}
