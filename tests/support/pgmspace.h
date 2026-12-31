#pragma once
// Host adaptor for the ESP8266 core's libb64 decoder.
#define PROGMEM
#define pgm_read_byte(p) (*(p))
