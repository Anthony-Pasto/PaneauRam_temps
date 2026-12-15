/**
 * @file balance.h
 * @author Anthony
 * @date 2026-12-15
 * @brief Declare la lecture et la validation des trames de la balance.
 */
#pragma once

#include "SerialPort.h"
#include <array>

bool lireTrameBalance(SerialPort &port, std::array<unsigned char, 18> &trame);
