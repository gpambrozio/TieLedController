# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project Overview

Audio visualizer for Adafruit Flora (ATmega32U4) with multiple display modes controlled via capacitive touch. Based on Adafruit Industries' Piccolo project.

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
- **Touch Pins**: D6 (send), D9 (receive)

### Connections
- 3.3V to mic amp+ AND Arduino AREF pin (critical for ADC reference)
- GND to mic amp-
- Pin D10 (A10) to mic amp output
- NeoPixel data to pin 12
- Capacitive touch: 1M-10M resistor between D6 and D9, touch pad on D9

## Modes

Touch the capacitive pad to cycle through modes:

1. **FFT Visualizer**: Frequency spectrum display - each LED represents a frequency bin
2. **Rainbow**: Continuously scrolling rainbow animation
3. **VU Meter**: Audio level meter from bottom (blue) to top (red) of LED strip

### Adding New Modes

1. Add to the `Mode` enum (before `MODE_COUNT`)
2. Forward declare the mode function
3. Add function pointer to `modes[]` array (same order as enum)
4. Add name to `modeNames[]` array
5. Implement the mode function (called repeatedly in loop)

## Architecture

Single-file embedded project (`src/main.cpp`) with the following flow:

1. **ADC Interrupt** (`ISR(ADC_vect)`): Free-running ADC captures 64 audio samples at ~9615Hz
2. **FFT Processing**: ArduinoFFT computes frequency spectrum from samples
3. **Signal Processing**: Noise floor subtraction and EQ scaling applied via PROGMEM lookup tables
4. **Dynamic Scaling**: Rolling min/max averages prevent jumpy display at low volumes
5. **LED Output**: Each LED maps to a frequency bin, displayed as intensity
6. **Touch Handling**: CapacitiveSensor library checks for touch input to cycle modes

### Key Constants
- `NUM_LEDS`: Number of LEDs in strip (default: 27)
- `SAMPLES`: FFT sample count, must be power of 2 (default: 64)
- `ADC_CHANNEL`: 13 for Flora's D10/A10 pin
- `TOUCH_THRESHOLD`: Capacitive touch sensitivity (default: 50)

### Memory Constraints
RAM usage is ~48% with current configuration.

## Dependencies

Managed via PlatformIO (`platformio.ini`):
- Adafruit NeoPixel ^1.12.0
- arduinoFFT ^2.0.2
- CapacitiveSensor ^0.5.1

## Notes

- Timer0 is disabled after setup for consistent ADC timing, breaking `delay()` and `millis()`. Use `simpleDelay()` instead.
- `sample.ino` contains the original Piccolo reference implementation using the older ffft library.
