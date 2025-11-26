/*
 * Audio Visualizer for Adafruit Flora
 *
 * A tiny Arduino-based audio visualizer that displays frequency spectrum
 * on NeoPixel LEDs using FFT analysis of microphone input.
 *
 * Hardware requirements:
 * - Adafruit Flora (ATmega32U4)
 * - Adafruit Electret Microphone Amplifier (ID: 1063)
 * - NeoPixel LED strip
 *
 * Connections:
 * - 3.3V to mic amp+ and Arduino AREF pin <-- important!
 * - GND to mic amp-
 * - Pin D10 (A10) to mic amp output (ADC channel 13 on Flora)
 * - NeoPixel data pin to Flora pin 12
 *
 * Based on Adafruit Industries' Piccolo project.
 * Distributed under the BSD license.
 */

#include <Arduino.h>
#include <Adafruit_NeoPixel.h>
#include <arduinoFFT.h>
#include <util/delay.h>

// Configuration
constexpr uint8_t NUM_LEDS = 27;
constexpr uint8_t LED_COPIES = 1;
constexpr uint8_t LED_PIN = 12;

// FFT Configuration
// SAMPLES should be a power of 2. 64 samples at ~9600Hz (reduced to save RAM)
constexpr uint16_t SAMPLES = 64;
constexpr uint16_t HALF_SAMPLES = SAMPLES / 2;

// Flora uses ATmega32U4, pin D10 (A10) maps to ADC channel 13
constexpr uint8_t ADC_CHANNEL = 13;

constexpr uint8_t MAX_COLS = NUM_LEDS;  // One column per LED
constexpr uint8_t AVG_COUNT = 3;

// NeoPixel strip
Adafruit_NeoPixel strip(NUM_LEDS * LED_COPIES, LED_PIN, NEO_GRB + NEO_KHZ800);

// FFT buffers (using float to save RAM on AVR)
float vReal[SAMPLES];
float vImag[SAMPLES];
ArduinoFFT<float> FFT(vReal, vImag, SAMPLES, 9615);

// Audio capture
volatile int16_t capture[SAMPLES];
volatile uint8_t samplePos = 0;
volatile bool samplingComplete = false;

// Spectrum processing
uint8_t finalValue[MAX_COLS];
int col[MAX_COLS][AVG_COUNT];
int minLvlAvg[MAX_COLS];
int maxLvlAvg[MAX_COLS];
uint8_t colCount = 0;

// Debug
uint16_t loopCount = 0;

/*
 * Noise floor subtraction table - low-level noise subtracted from each FFT bin.
 * These values were determined through testing with various audio sources.
 */
const uint8_t noise[HALF_SAMPLES] PROGMEM = {
    16, 12, 12, 10, 8, 8, 8, 8, 6, 8, 8, 6, 5, 6, 6, 8,
    5, 4, 5, 4, 6, 5, 6, 5, 4, 5, 6, 4, 5, 6, 8, 8
};

/*
 * EQ scaling table - compensates for typical audio frequency distribution.
 * Most music is bass-heavy, so we attenuate lower frequencies more.
 * Values are inverted (255 = full attenuation, 0 = no attenuation).
 */
const uint8_t eq[HALF_SAMPLES] PROGMEM = {
    255, 175, 218, 225, 220, 198, 147, 99, 68, 47, 33, 22, 14, 8, 4, 2,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
};

// Fill all LEDs with a single color
void colorWipe(uint32_t color) {
    for (uint16_t i = 0; i < strip.numPixels(); i++) {
        strip.setPixelColor(i, color);
    }
    strip.show();
}

// Simple delay that works without Timer0
void simpleDelay(uint16_t ms) {
    for (uint16_t i = 0; i < ms; i++) {
        _delay_ms(1);
    }
}

// Test pattern to verify LEDs are working
void testPattern() {
    Serial.println(F("Running LED test pattern..."));

    // All red
    Serial.println(F("Red"));
    colorWipe(strip.Color(255, 0, 0));
    simpleDelay(500);

    // All green
    Serial.println(F("Green"));
    colorWipe(strip.Color(0, 255, 0));
    simpleDelay(500);

    // All blue
    Serial.println(F("Blue"));
    colorWipe(strip.Color(0, 0, 255));
    simpleDelay(500);

    // Chase pattern
    Serial.println(F("Chase"));
    for (uint8_t i = 0; i < strip.numPixels(); i++) {
        strip.setPixelColor(i, strip.Color(255, 255, 255));
        strip.show();
        simpleDelay(50);
        strip.setPixelColor(i, 0);
    }

    // All off
    colorWipe(0);
    Serial.println(F("Test complete"));
}

void setupADC() {
    // Init ADC free-run mode; f = (16MHz / prescaler) / 13 cycles/conversion
    // Flora ADC channel 13 corresponds to A9

    // Channel selection for channels 8-15 on ATmega32U4
    ADMUX = _BV(REFS0) | (ADC_CHANNEL - 8);  // Right-adjust, use AREF pin

    ADCSRA = _BV(ADEN) |   // ADC enable
             _BV(ADSC) |   // ADC start
             _BV(ADATE) |  // Auto trigger
             _BV(ADIE) |   // Interrupt enable
             _BV(ADPS2) | _BV(ADPS1) | _BV(ADPS0);  // 128:1 prescaler -> 9615 Hz

    // For ADC channels 8-15 on ATmega32U4
    ADCSRB = B100000;  // MUX5 bit set for channels 8-15
    DIDR2 = 1 << (ADC_CHANNEL - 8);  // Disable digital input on ADC pin
}

void setup() {
    // Initialize NeoPixel strip FIRST - before anything else
    strip.begin();

    // Run LED test pattern immediately
    testPattern();

    // Initialize Serial for debug output
    Serial.begin(9600);
    while (!Serial && millis() < 3000) {
        // Wait for serial port (USB) - timeout after 3 seconds
    }
    Serial.println(F("Audio Visualizer starting..."));
    Serial.print(F("NUM_LEDS: ")); Serial.println(NUM_LEDS);
    Serial.print(F("LED_PIN: ")); Serial.println(LED_PIN);

    // Initialize level tracking arrays
    memset(col, 0, sizeof(col));
    for (uint8_t i = 0; i < MAX_COLS; i++) {
        minLvlAvg[i] = 0;
        maxLvlAvg[i] = 512;
    }

    // Configure ADC for free-running audio sampling
    Serial.println(F("Configuring ADC..."));
    setupADC();

    // Disable Timer0 for more consistent ADC timing
    // Note: This breaks delay() and millis() after this point
    TIMSK0 = 0;

    sei();  // Enable interrupts
    Serial.println(F("Setup complete, starting main loop"));
}

void loop() {
    // Wait for audio sampling to complete
    while (!samplingComplete) {
        // Busy wait
    }

    // Copy captured samples to FFT input buffer
    for (uint16_t i = 0; i < SAMPLES; i++) {
        vReal[i] = capture[i];
        vImag[i] = 0;
    }

    // Reset sampling
    samplePos = 0;
    samplingComplete = false;
    ADCSRA |= _BV(ADIE);  // Resume sampling interrupt

    // Perform FFT
    FFT.windowing(FFTWindow::Hamming, FFTDirection::Forward);
    FFT.compute(FFTDirection::Forward);
    FFT.complexToMagnitude();

    // Process spectrum: remove noise and apply EQ
    for (uint8_t x = 0; x < HALF_SAMPLES; x++) {
        uint8_t noiseFloor = pgm_read_byte(&noise[x]) + 8;  // Higher offset to reduce sensitivity
        uint8_t eqValue = pgm_read_byte(&eq[x]);

        if (vReal[x] <= noiseFloor) {
            vReal[x] = 0;
        } else {
            vReal[x] = ((vReal[x] - noiseFloor) * (256.0 - eqValue)) / 256.0;
        }
    }

    // Map spectrum to LED columns with dynamic level adjustment
    for (uint8_t x = 0; x < MAX_COLS; x++) {
        // Store current spectrum value (offset by 2 to skip DC component)
        col[x][colCount] = (int)vReal[x + 2];

        // Find min/max over recent frames for dynamic scaling
        int minLvl = col[x][0];
        int maxLvl = col[x][0];
        for (uint8_t i = 1; i < AVG_COUNT; i++) {
            if (col[x][i] < minLvl) minLvl = col[x][i];
            else if (col[x][i] > maxLvl) maxLvl = col[x][i];
        }

        // Maintain minimum range to prevent jumpy display at low volumes
        // This also allows the graph to go to zero when no sound is playing
        if ((maxLvl - minLvl) < 8) maxLvl = minLvl + 8;

        // Update rolling averages (dampen min/max levels)
        minLvlAvg[x] = (minLvlAvg[x] * 7 + minLvl) >> 3;
        maxLvlAvg[x] = (maxLvlAvg[x] * 7 + maxLvl) >> 3;

        // Scale to 0-255 based on dynamic range
        long level = 255L * (col[x][colCount] - minLvlAvg[x]) /
                     (long)(maxLvlAvg[x] - minLvlAvg[x]);

        // Clip and convert to byte
        uint8_t c;
        if (level < 0L) c = 0;
        else if (level > 255) c = 255;
        else c = (uint8_t)level;

        // Scale down for LED brightness (original used >>2)
        finalValue[x] = c >> 2;
    }

    // Update NeoPixel LEDs
    // Each LED gets brightness from one frequency bin
    for (uint8_t x = 0; x < NUM_LEDS; x++) {
        uint8_t val = finalValue[x];
        for (uint8_t i = 0; i < LED_COPIES; i++) {
            strip.setPixelColor(
                x + i * NUM_LEDS,
                strip.Color(val, val >> 1, 0)  // Orange-ish color based on intensity
            );
        }
    }
    strip.show();

    // Debug output every 50 frames
    if (++loopCount >= 50) {
        loopCount = 0;
        Serial.print(F("LED0: R="));
        Serial.print(finalValue[0]);
        Serial.print(F(" G="));
        Serial.print(finalValue[1]);
        Serial.print(F(" | FFT[10-14]: "));
        for (uint8_t i = 10; i < 15; i++) {
            Serial.print((int)vReal[i]);
            Serial.print(F(" "));
        }
        Serial.println();
    }

    // Advance frame counter
    if (++colCount >= AVG_COUNT) colCount = 0;
}

// Audio-sampling interrupt service routine
ISR(ADC_vect) {
    constexpr int16_t NOISE_THRESHOLD = 16;  // Increased from 4 to reduce sensitivity
    int16_t sample = ADC;  // Read 10-bit ADC value (0-1023)

    // Apply noise gate and center around zero for FFT
    // Silent samples (near 512) are zeroed, others are sign-converted to -512..+511
    if ((sample > (512 - NOISE_THRESHOLD)) && (sample < (512 + NOISE_THRESHOLD))) {
        capture[samplePos] = 0;
    } else {
        capture[samplePos] = sample - 512;
    }

    // Check if buffer is full
    if (++samplePos >= SAMPLES) {
        ADCSRA &= ~_BV(ADIE);  // Disable interrupt
        samplingComplete = true;
    }
}
