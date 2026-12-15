/**
 * @file balance.cpp
 * @author Anthony
 * @date 2026-12-15
 * @brief Lit et valide les trames recues de la balance.
 */
#include "balance.h"

bool lireTrameBalance(SerialPort &port, std::array<unsigned char, 18> &trame)
{
    while (true)
    {
        const int debut = port.readBytes(&trame[0], 1, 1000);
        if (debut < 0)
            return false;
        if (debut != 1 || trame[0] != 0x02)
            continue;

        const int suite = port.readBytes(&trame[1], 17, 100);
        if (suite < 0)
            return false;
        if (suite == 17 && trame[16] == 0x0D)
            return true;
    }
}
