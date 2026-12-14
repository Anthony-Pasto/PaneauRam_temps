#ifndef POWERMETER_H
#define POWERMETER_H

#include "SerialPort.h"
struct PowerMeterReading
{
    float VAN = 0;
    float VBN = 0;
    float VAB = 0;
    float IA  = 0;
    float IB  = 0;
    float KW  = 0;
    float FP  = 0;
    float KWh = 0;

    bool connexion = false;
};

PowerMeterReading lireCompteur(SerialPort &port, bool motsInverses = false);

#endif
