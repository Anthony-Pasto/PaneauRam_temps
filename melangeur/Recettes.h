/**
 * @file Recettes.h
 * @author Anthony
 * @date 2026-12-15
 * @brief Declare les donnees et operations de gestion des recettes.
 */
#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <functional>
#include <queue>
#include <string>

class Recettes
{
public:
    using Horloge = std::chrono::steady_clock;

    bool ajouter(const std::string& texte);
    void go();
    void stop();
    void flush();
    void mesurer(double grammes, Horloge::time_point recuA);
    void attendreMesure();
    void perdreMesure();
    void actualiser(bool demarrageAutorise,
                    const std::function<bool(std::size_t, bool)>& commanderMoteur);

    bool moteurAArreter() const { return moteurActif; }
    const std::string& statut() const { return dernierStatut; }
    const std::string& message() const { return dernierMessage; }

private:
    using Quantites = std::array<int, 3>;

    enum class Etat { EnAttente, EnCours, EnPause, AAbandonner };

    std::queue<Quantites> file;
    Quantites recette{};
    Etat etat = Etat::EnAttente;
    std::string dernierStatut = "IDLE";
    std::string dernierMessage;
    std::size_t ingredient = 0;
    bool moteurActif = false;
    bool arretDemande = false;
    bool ingredientTermine = false;
    bool poidsValide = false;
    bool referencePrise = false;
    double poids = 0;
    double poidsReference = 0;
    int seuilArret = 0;
    Horloge::time_point derniereMesure{};
    Horloge::time_point debutPoidsStable{};
    Horloge::time_point mesureDepuis{};
};
