#ifndef OUTPUT_H
#define OUTPUT_H

#include <Arduino.h>

// ============================================================
// INITIALIZATION
// ============================================================

bool initOutput();

// ============================================================
// RGB LED - GPIO48
// ============================================================

void ledSetColor(
    uint8_t red,
    uint8_t green,
    uint8_t blue
);

void ledOn();
void ledOff();

void ledRed();
void ledGreen();
void ledBlue();
void ledYellow();

void ledBlink(
    uint8_t times = 3,
    uint16_t onMs = 120,
    uint16_t offMs = 120
);

void ledBlinkError(
    uint8_t times = 3,
    uint16_t onMs = 150,
    uint16_t offMs = 150
);

// ============================================================
// BUZZER
// ============================================================

void buzzerOn();
void buzzerOff();

void buzzerBeep(
    uint16_t durationMs = 45
);

void buzzerRFID();
void buzzerKey();
void buzzerCancel();

void buzzerSuccess();
void buzzerError();

// ============================================================
// RELAY - GPIO19
// ============================================================

void relayOn();
void relayOff();
bool isRelayOn();

// ============================================================
// COMBINED FEEDBACK & DROWSINESS ALERTS
// ============================================================

void outputSuccess();
void outputError();

// Cảnh báo buồn ngủ sớm (Mức 1)
void outputDrowsyWarnPulse();

// Báo động buồn ngủ nguy hiểm tại cabin (Mức 2 - còi to + chớp đỏ)
void outputDrowsyAlarmPulse();

#endif
