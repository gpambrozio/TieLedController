# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project Overview

Audio visualizer for Adafruit Flora (ATmega32U4) that displays frequency spectrum on NeoPixel LEDs using FFT analysis of microphone input. Based on Adafruit Industries' Piccolo project.

## Build Commands

```bash
# Build the project
pio run

# Upload to device
pio run --target upload

# Clean build
pio run --target clean

# Monitor serial output (9600 baud)
pio device monitor
```

## Hardware Configuration

- **Board**: Adafruit Flora (ATmega32U4)
- **Microphone**: Adafruit Electret Microphone Amplifier (ID: 1063)
- **LEDs**: NeoPixel strip (27 LEDs by default)
- **ADC Channel**: 13 (Flora pin D10/A10)
- **LED Data Pin**: 12

### Connections
- 3.3V to mic amp+ AND Arduino AREF pin (critical for ADC reference)
- GND to mic amp-
- Pin D10 (A10) to mic amp output
- NeoPixel data to pin 12

## Architecture

Single-file embedded project (`src/main.cpp`) with the following flow:

1. **ADC Interrupt** (`ISR(ADC_vect)`): Free-running ADC captures 64 audio samples at ~9615Hz
2. **FFT Processing**: ArduinoFFT computes frequency spectrum from samples
3. **Signal Processing**: Noise floor subtraction and EQ scaling applied via PROGMEM lookup tables
4. **Dynamic Scaling**: Rolling min/max averages prevent jumpy display at low volumes
5. **LED Output**: Each LED maps to a frequency bin, displayed as intensity

### Key Constants
- `NUM_LEDS`: Number of LEDs in strip (default: 27)
- `SAMPLES`: FFT sample count, must be power of 2 (default: 64)
- `ADC_CHANNEL`: 13 for Flora's D10/A10 pin

### Memory Constraints
RAM usage is ~93% due to FFT buffers. If unstable, reduce `NUM_LEDS` or `SAMPLES`.

## Dependencies

Managed via PlatformIO (`platformio.ini`):
- Adafruit NeoPixel ^1.12.0
- arduinoFFT ^2.0.2

## Notes

- Timer0 is disabled after setup for consistent ADC timing, breaking `delay()` and `millis()`. Use `simpleDelay()` instead.
- `sample.ino` contains the original Piccolo reference implementation using the older ffft library.
