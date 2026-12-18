#ifndef RFID_H
#define RFID_H

#include <Arduino.h>

bool initRFID();
bool readRFID(String &uid);
bool rfidReaderOK();
bool recoverRFID();

#endif