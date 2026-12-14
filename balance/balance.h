#pragma once

#include "SerialPort.h"
#include <array>

bool lireTrameBalance(SerialPort &port, std::array<unsigned char, 18> &trame);
