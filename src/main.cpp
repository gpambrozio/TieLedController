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
 * - Capacitive touch pad (conductive fabric/foil)
 * - High-value resistor (1M-10M) for capacitive sensing
 *
 * Connections:
 * - 3.3V to mic amp+ and Arduino AREF pin <-- important!
 * - GND to mic amp-
 * - Pin D10 (A10) to mic amp output (ADC channel 13 on Flora)
 * - NeoPixel data pin to Flora pin 12
 * - Capacitive touch: D9 to touch pad, 1M-10M resistor between D6 and D9
 *
 * Based on Adafruit Industries' Piccolo project.
 * Distributed under the BSD license.
 */

#include <Arduino.h>
#include <Adafruit_NeoPixel.h>
#include <arduinoFFT.h>
#include <CapacitiveSensor.h>
#include <util/delay.h>

// =============================================================================
// Configuration
// =============================================================================

constexpr uint8_t NUM_LEDS = 27;
constexpr uint8_t LED_COPIES = 1;
constexpr uint8_t LED_PIN = 12;

// Capacitive touch pins (single button to cycle modes)
constexpr uint8_t TOUCH_SEND_PIN = 6;   // Send pin
constexpr uint8_t TOUCH_RECEIVE_PIN = 9; // Receive pin (touch pad connects here)

// Touch sensitivity
constexpr long TOUCH_THRESHOLD = 50;   // Adjust based on your resistor values

// FFT Configuration
// SAMPLES should be a power of 2. 64 samples at ~9600Hz (reduced to save RAM)
constexpr uint16_t SAMPLES = 64;
constexpr uint16_t HALF_SAMPLES = SAMPLES / 2;
// Flora uses ATmega32U4, pin D10 (A10) maps to ADC channel 13
constexpr uint8_t ADC_CHANNEL = 13;
constexpr uint8_t MAX_COLS = NUM_LEDS;  // One column per LED
constexpr uint8_t AVG_COUNT = 3;

// =============================================================================
// Mode System
// =============================================================================

// Add new modes here - just add to enum and implement the function
enum class Mode : uint8_t {
    FFT_VISUALIZER = 0,
    RAINBOW,
    VU_METER,
    // Add new modes above this line
    MODE_COUNT  // Keep this last
};

// Forward declarations for mode functions
void modeFFTVisualizer();
void modeRainbow();
void modeVUMeter();

// Mode function pointer type
typedef void (*ModeFunction)();

// Mode registry - add new mode functions here in same order as enum
const ModeFunction modes[] = {
    modeFFTVisualizer,
    modeRainbow,
    modeVUMeter,
};

// Mode names for serial output
const char* const modeNames[] = {
    "FFT Visualizer",
    "Rainbow",
    "VU Meter",
};

// Current mode
Mode currentMode = Mode::VU_METER;

// =============================================================================
// Global Objects
// =============================================================================

// NeoPixel strip
Adafruit_NeoPixel strip(NUM_LEDS * LED_COPIES, LED_PIN, NEO_GRB + NEO_KHZ800);

// Capacitive touch sensor (single button)
CapacitiveSensor touchSensor(TOUCH_SEND_PIN, TOUCH_RECEIVE_PIN);  // D6 send, D9 receive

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

// Rainbow mode state
uint16_t rainbowHue = 0;

// VU Meter mode state
uint16_t vuPeak = 0;        // Current peak level
uint16_t vuPeakDecay = 0;   // Decaying peak for smoothing

// Touch debouncing
uint32_t lastTouchTime = 0;

// Frame counter for periodic operations
uint16_t frameCount = 0;

// =============================================================================
// Lookup Tables (PROGMEM)
// =============================================================================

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

// =============================================================================
// Utility Functions
// =============================================================================

// Simple delay that works without Timer0
void simpleDelay(uint16_t ms) {
    for (uint16_t i = 0; i < ms; i++) {
        _delay_ms(1);
    }
}

// Fill all LEDs with a single color
void colorWipe(uint32_t color) {
    for (uint16_t i = 0; i < strip.numPixels(); i++) {
        strip.setPixelColor(i, color);
    }
    strip.show();
}

// Convert HSV to RGB color
uint32_t hsvToColor(uint16_t hue, uint8_t sat, uint8_t val) {
    return strip.ColorHSV(hue, sat, val);
}

// =============================================================================
// Mode Management
// =============================================================================

void nextMode() {
    uint8_t m = static_cast<uint8_t>(currentMode);
    m = (m + 1) % static_cast<uint8_t>(Mode::MODE_COUNT);
    currentMode = static_cast<Mode>(m);

    Serial.print(F("Mode: "));
    Serial.println(modeNames[m]);

    // Clear strip on mode change
    colorWipe(0);
}

// =============================================================================
// Touch Handling
// =============================================================================

void checkTouch() {
    // Simple frame-based debouncing (since millis() is broken)
    static uint8_t debounceCounter = 0;
    if (debounceCounter > 0) {
        debounceCounter--;
        return;
    }

    long val = touchSensor.capacitiveSensor(30);  // More samples for reliability

    if (val > TOUCH_THRESHOLD) {
        nextMode();
        debounceCounter = 10;  // Debounce (called every 20 frames)
    }
}

// =============================================================================
// Mode: FFT Visualizer
// =============================================================================

void setupADC() {
    // Init ADC free-run mode; f = (16MHz / prescaler) / 13 cycles/conversion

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

void modeFFTVisualizer() {
    // Ensure ADC interrupt is enabled
    if (!(ADCSRA & _BV(ADIE)) && !samplingComplete) {
        ADCSRA |= _BV(ADIE);
    }

    // Wait for audio sampling to complete (blocking for best audio response)
    while (!samplingComplete) {
        // Busy wait - don't do anything else during sampling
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

        finalValue[x] = c >> 2;
    }

    // Update LEDs
    for (uint8_t x = 0; x < NUM_LEDS; x++) {
        uint8_t val = finalValue[x];
        for (uint8_t i = 0; i < LED_COPIES; i++) {
            strip.setPixelColor(x + i * NUM_LEDS,
                strip.Color(val, val >> 1, 0));
        }
    }
    strip.show();

    if (++colCount >= AVG_COUNT) colCount = 0;
}

// =============================================================================
// Mode: Rainbow
// =============================================================================

void modeRainbow() {
    // Disable ADC interrupt in non-FFT modes to save power
    ADCSRA &= ~_BV(ADIE);

    // Update rainbow - each LED has a different hue offset
    uint16_t hueStep = 65536L / strip.numPixels();
    for (uint16_t i = 0; i < strip.numPixels(); i++) {
        uint16_t pixelHue = rainbowHue + (i * hueStep);
        strip.setPixelColor(i, hsvToColor(pixelHue, 255, 150));
    }
    strip.show();

    // Advance hue for next frame
    rainbowHue += 256;

    // Slow down the animation
    simpleDelay(20);
}

// =============================================================================
// Mode: VU Meter
// =============================================================================

void modeVUMeter() {
    // Ensure ADC interrupt is enabled
    if (!(ADCSRA & _BV(ADIE)) && !samplingComplete) {
        ADCSRA |= _BV(ADIE);
    }

    // Wait for audio sampling to complete
    while (!samplingComplete) {
        // Busy wait
    }

    // Find peak amplitude from samples
    uint16_t peak = 0;
    for (uint16_t i = 0; i < SAMPLES; i++) {
        int16_t sample = capture[i];
        uint16_t absSample = (sample < 0) ? -sample : sample;
        if (absSample > peak) peak = absSample;
    }

    // Reset sampling
    samplePos = 0;
    samplingComplete = false;
    ADCSRA |= _BV(ADIE);

    // Apply some smoothing - fast attack, slow decay
    if (peak > vuPeakDecay) {
        vuPeakDecay = peak;  // Fast attack
    } else {
        vuPeakDecay = (vuPeakDecay * 7) >> 3;  // Slow decay
    }

    // Map peak to number of LEDs (0-512 range maps to 0-NUM_LEDS)
    // Using vuPeakDecay for smoother display
    uint8_t numLit = map(vuPeakDecay, 0, 400, 0, NUM_LEDS);
    if (numLit > NUM_LEDS) numLit = NUM_LEDS;

    // Clear all LEDs first
    for (uint8_t i = 0; i < NUM_LEDS; i++) {
        strip.setPixelColor(i, 0);
    }

    // Light LEDs from end (bottom of tie) towards start (top)
    // Color changes based on level: blue -> purple -> red
    for (uint8_t i = 0; i < numLit; i++) {
        uint8_t ledIndex = NUM_LEDS - 1 - i;  // Start from end

        // Calculate color based on position in the bar
        // Bottom LEDs (low level) = blue, top LEDs (high level) = red
        // Use numLit so colors always span full range regardless of bar height
        uint8_t position = (numLit > 1) ? (i * 255) / (numLit - 1) : 0;

        // Blue (43690) -> Purple -> Red (0)
        // Map position 0-255 to hue 43690-0
        uint16_t hue = 43690 - ((uint32_t)position * 43690 / 255);

        // Brightness based on how close to the peak
        uint8_t brightness = 180;
        if (i == numLit - 1) brightness = 255;  // Peak LED brighter

        strip.setPixelColor(ledIndex, hsvToColor(hue, 255, brightness));
    }

    strip.show();
}

// =============================================================================
// Test Pattern
// =============================================================================

void testPattern() {
    Serial.println(F("LED test..."));

    colorWipe(strip.Color(255, 0, 0));
    simpleDelay(300);

    colorWipe(strip.Color(0, 255, 0));
    simpleDelay(300);

    colorWipe(strip.Color(0, 0, 255));
    simpleDelay(300);

    colorWipe(0);
    Serial.println(F("Test complete"));
}

// =============================================================================
// Setup & Loop
// =============================================================================

void setup() {
    // Initialize NeoPixel strip
    strip.begin();
    testPattern();

    // Initialize Serial
    Serial.begin(9600);
    while (!Serial && millis() < 3000);

    Serial.println(F("Audio Visualizer v2.0"));
    Serial.print(F("Modes: "));
    Serial.println(static_cast<uint8_t>(Mode::MODE_COUNT));

    // Initialize capacitive touch
    touchSensor.set_CS_AutocaL_Millis(0xFFFFFFFF);  // Disable auto-calibration
    touchSensor.set_CS_Timeout_Millis(10);  // Timeout after 10ms to prevent slowdown

    // Initialize FFT level tracking
    memset(col, 0, sizeof(col));
    for (uint8_t i = 0; i < MAX_COLS; i++) {
        minLvlAvg[i] = 0;
        maxLvlAvg[i] = 512;
    }

    // Configure ADC for free-running audio sampling
    setupADC();

    // Disable Timer0 for more consistent ADC timing
    // Note: This breaks delay() and millis() after this point
    TIMSK0 = 0;

    sei();  // Enable interrupts

    Serial.print(F("Mode: "));
    Serial.println(modeNames[static_cast<uint8_t>(currentMode)]);
}

void loop() {
    // Execute current mode
    modes[static_cast<uint8_t>(currentMode)]();

    // Check for mode changes via touch
    if (++frameCount >= 5) {
        frameCount = 0;
        checkTouch();
    }
}

// =============================================================================
// ADC Interrupt
// =============================================================================

// Audio-sampling interrupt service routine
ISR(ADC_vect) {
    constexpr int16_t NOISE_THRESHOLD = 16;  // Noise gate threshold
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
