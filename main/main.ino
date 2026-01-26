#include <EEPROM.h>
#include <Encoder.h>

// ═══════════════════════════════════════════════════════════════════════════════
// Competition parameters (units match competition announcements)
// ═══════════════════════════════════════════════════════════════════════════════

// Target distance in meters (7.00-10.00 m as announced)
constexpr double target_distance_m = 7.0;

// Calibration offset in cm
constexpr double offset_cm = 0;

// Additional delay in seconds before starting run
constexpr uint16_t start_delay_sec = 0;

// PWM value for constant cruise speed
constexpr int cruise_pwm = 100;

// ═══════════════════════════════════════════════════════════════════════════════
// Define wire ports
// ═══════════════════════════════════════════════════════════════════════════════
#define ENCA 2
#define ENCB 3
#define BUTTON 12

#define MOTOR_EN 4  // Motor driver enable pin (directly on H-bridge chip)

#define DIR1 8
#define DIR2 7
#define MOTOR 9

#define STARTUP_BOOST 255        // Higher PWM to overcome static friction
#define STARTUP_THRESHOLD_MM 5.0 // Distance in mm before considering "moving"

// Braking configuration
// Start braking when within this distance (m) - cruise until this point
constexpr double brake_start_m = 1.0;

// Reverse braking: proportional braking from brake_start down to crawl_start
constexpr double reverse_brake_pwm = 25.0; // Gentler reverse braking (was 40)

// Final crawl phase: slow constant speed for last 10cm for precise stopping
constexpr double crawl_start_cm = 10.0; // Start crawl at 10cm from target
constexpr double crawl_pwm = 70.0;      // Crawl speed (with safety margin)

// ═══════════════════════════════════════════════════════════════════════════════
// Button timing
// ═══════════════════════════════════════════════════════════════════════════════
#define LONG_PRESS_MS 3000
#define DEBOUNCE_MS 50

// ═══════════════════════════════════════════════════════════════════════════════
// Logging configuration
// ═══════════════════════════════════════════════════════════════════════════════
#define MAX_LOG_ENTRIES                                                        \
    126 // Fits in 1KB EEPROM (126 * 8 = 1008 bytes + 10 bytes summary = 1018
        // bytes)
#define LOG_INTERVAL_MS                                                        \
    40 // Log every 40ms (for 5s run: 5000ms/40ms = 125 entries, close to 126
       // limit with safety margin)

// Log entry struct - 8 bytes per entry
struct LogEntry {
    uint16_t time_offset_ms; // ms since run start (max ~65s per run)
    int16_t distance_mm;     // distance traveled in mm
    int16_t error_mm;        // error in mm
    int8_t output;           // PID output (clamped to -127..127)
    uint8_t speed_phase;     // Bits 0-5: speed (0-63 mm/20ms), Bits 6-7: phase
};

// Phase values for logging
#define PHASE_BRAKE 0
#define PHASE_CRAWL 1
#define PHASE_KICK 2
#define PHASE_STOP 3

// Run summary stored in EEPROM (after log entries)
struct RunSummary {
    uint16_t magic;             // Magic number to validate data (0x4E49 = "NI")
    uint16_t logCount;          // Number of log entries
    uint16_t duration_ms;       // Total duration of run in ms
    uint16_t target_mm;         // Target distance in mm
    uint16_t measured_mm;       // Actual measured distance traveled in mm
    uint16_t boost_duration_ms; // Startup boost duration in ms
    uint16_t boost_iterations;  // Number of boost loop iterations
    uint16_t boost_distance_mm; // Distance traveled during boost in mm
    // Total: 16 bytes (fits with 126 entries: 126*8 + 16 = 1024 bytes)
};

// Log storage (RAM during run, saved to EEPROM after)
LogEntry logBuffer[MAX_LOG_ENTRIES];
uint16_t logCount = 0;

// Button state
int buttonState = HIGH;
int lastButtonState = HIGH;
unsigned long buttonPressStart = 0;
bool buttonHandled = false;

double wheel_diameter = 35.1;

// Encoder
Encoder enc(ENCA, ENCB);

// wheel to rotations
double cpwr = 211.2;
double wheel_c = (PI * wheel_diameter);

// Returns the rotations needed for a distance (millimeters)
double distance2count(double distance) { return distance * (cpwr / wheel_c); }

// Returns the distance traveled (millimeters) in rotations
double count2distance(double count) { return count / (cpwr / wheel_c); }

// Log a single data point
void logDataPoint(unsigned long runStartTime, double distance_traveled,
                  double error, double output, double speed = 0,
                  uint8_t phase = PHASE_BRAKE) {
    if (logCount >= MAX_LOG_ENTRIES) {
        return; // Buffer full
    }

    LogEntry *entry = &logBuffer[logCount];
    entry->time_offset_ms = (uint16_t)(millis() - runStartTime);
    entry->distance_mm = (int16_t)constrain(distance_traveled, -32767, 32767);
    entry->error_mm = (int16_t)constrain(error, -32767, 32767);
    entry->output = (int8_t)constrain(output, -127, 127);
    // Pack speed (bits 0-5, max 63) and phase (bits 6-7) into one byte
    uint8_t speedVal = (uint8_t)constrain(speed, 0, 63);
    entry->speed_phase = speedVal | ((phase & 0x03) << 6);

    logCount++;
}

// Save run to EEPROM
// Note: EEPROM writes are slow (~3.3ms per byte). This function will block for
// approximately 3-4 seconds when writing a full run (126 entries × 8 bytes + 16
// byte summary = 1024 bytes).
void saveRunToEEPROM(uint16_t duration_ms, uint16_t target_mm,
                     uint16_t measured_mm, uint16_t boost_duration_ms,
                     uint16_t boost_iterations, uint16_t boost_distance_mm) {
    Serial.print(F("Saving run to EEPROM..."));

    // Write log entries (starting at address 0)
    uint16_t addr = 0;
    for (uint16_t i = 0; i < logCount && i < MAX_LOG_ENTRIES; i++) {
        EEPROM.put(addr, logBuffer[i]);
        addr += sizeof(LogEntry);
    }

    // Write run summary at fixed address (after MAX_LOG_ENTRIES space)
    // This ensures consistent address regardless of actual logCount
    RunSummary summary;
    summary.magic = 0x4E49; // "NI"
    summary.logCount = logCount;
    summary.duration_ms = duration_ms;
    summary.target_mm = target_mm;
    summary.measured_mm = measured_mm;
    summary.boost_duration_ms = boost_duration_ms;
    summary.boost_iterations = boost_iterations;
    summary.boost_distance_mm = boost_distance_mm;

    uint16_t summaryAddr = MAX_LOG_ENTRIES * sizeof(LogEntry);
    EEPROM.put(summaryAddr, summary);

    Serial.print(F(" done. "));
    Serial.print(logCount);
    Serial.println(F(" entries saved."));
}

// Load run from EEPROM
// Note: EEPROM reads are fast (~0.1ms per byte). This function typically
// completes in under 200ms when loading a full run (126 entries × 8 bytes + 10
// byte summary = 1018 bytes).
bool loadRunFromEEPROM() {
    RunSummary summary;

    // Read summary from end of EEPROM
    uint16_t summaryAddr = MAX_LOG_ENTRIES * sizeof(LogEntry);
    EEPROM.get(summaryAddr, summary);

    // Validate magic number
    if (summary.magic != 0x4E49) {
        Serial.println(F("No valid run data in EEPROM."));
        return false;
    }

    // Read log entries
    logCount = min(summary.logCount, (uint16_t)MAX_LOG_ENTRIES);
    uint16_t addr = 0;
    for (uint16_t i = 0; i < logCount; i++) {
        EEPROM.get(addr, logBuffer[i]);
        addr += sizeof(LogEntry);
    }

    Serial.print(F("Loaded run: "));
    Serial.print(logCount);
    Serial.print(F(" entries, "));
    Serial.print(summary.duration_ms / 1000.0, 2);
    Serial.print(F(" s, target: "));
    Serial.print(summary.target_mm / 10.0);
    Serial.print(F(" cm, measured: "));
    Serial.print(summary.measured_mm / 10.0);
    Serial.print(F(" cm, boost: "));
    Serial.print(summary.boost_duration_ms / 1000.0, 2);
    Serial.print(F(" s"));
    Serial.println();

    return true;
}

// Dump logs from EEPROM to serial
void dumpLogsFromEEPROM() {
    if (!loadRunFromEEPROM()) {
        return;
    }

    RunSummary summary;
    uint16_t summaryAddr = MAX_LOG_ENTRIES * sizeof(LogEntry);
    EEPROM.get(summaryAddr, summary);

    Serial.println(F("=== LOG DUMP START ==="));
    Serial.print(F("Target: "));
    Serial.print(summary.target_mm / 10.0);
    Serial.print(F(" cm | Measured: "));
    Serial.print(summary.measured_mm / 10.0);
    Serial.print(F(" cm | Duration: "));
    Serial.print(summary.duration_ms / 1000.0, 2);
    Serial.print(F(" s | Entries: "));
    Serial.println(summary.logCount);
    Serial.print(F("Boost: "));
    Serial.print(summary.boost_duration_ms / 1000.0, 2);
    Serial.print(F(" s, "));
    Serial.print(summary.boost_iterations);
    Serial.print(F(" iterations, "));
    Serial.print(summary.boost_distance_mm / 10.0);
    Serial.println(F(" cm"));
    Serial.println();

    // Print header
    Serial.println(F("time_ms,distance_mm,error_mm,output,speed,phase"));

    // Print CSV data
    for (uint16_t i = 0; i < logCount; i++) {
        LogEntry *entry = &logBuffer[i];
        Serial.print(entry->time_offset_ms);
        Serial.print(',');
        Serial.print(entry->distance_mm);
        Serial.print(',');
        Serial.print(entry->error_mm);
        Serial.print(',');
        Serial.print(entry->output);
        Serial.print(',');
        Serial.print(entry->speed_phase & 0x3F); // Speed (bits 0-5)
        Serial.print(',');
        Serial.println((entry->speed_phase >> 6) & 0x03); // Phase (bits 6-7)
    }

    Serial.println(F("=== LOG DUMP END ==="));
}

// Reset log buffer (RAM only)
void resetLogs() {
    logCount = 0;
    Serial.println(F("Log buffer reset."));
}

// Clear EEPROM by invalidating magic number
// Note: Only writes 2 bytes (uint16_t), so completes in ~7ms (very fast).
void clearEEPROM() {
    uint16_t summaryAddr = MAX_LOG_ENTRIES * sizeof(LogEntry);
    uint16_t invalidMagic = 0x0000;
    EEPROM.put(summaryAddr, invalidMagic); // Invalidate magic number
    Serial.println(F("EEPROM cleared."));
}

// Code to run the car
void run(double distance) {
    enc.write(0);

    // Reset log buffer for new run
    logCount = 0;

    unsigned long runStartTime = millis();
    uint16_t target_mm = (uint16_t)min(distance, 65535.0);

    // Additional start delay
    if (start_delay_sec > 0) {
        delay(start_delay_sec * 1000);
    }

    // Startup boost to overcome static friction
    // Continue until movement is detected (no time limit)
    unsigned long boostStartTime = millis();
    unsigned long boostIterations = 0;
    set_motor(STARTUP_BOOST);
    while (abs(count2distance(enc.read())) <= STARTUP_THRESHOLD_MM) {
        // Wait for movement detection (using distance, not raw counts)
        delay(10); // Small delay to prevent excessive CPU usage
        boostIterations++;
    }
    unsigned long boostDuration = millis() - boostStartTime;
    double boostDistance = abs(count2distance(enc.read()));

    double error = distance;
    double brake_start_mm = brake_start_m * 1000.0;
    constexpr double crawl_start_mm = crawl_start_cm * 10.0;

    // Phase 1: Cruise at full speed until braking distance
    set_motor(cruise_pwm);
    while (error >= brake_start_mm) {
        error = distance - count2distance(enc.read());
    }

    // Log transition point: end of cruise, start of braking
    double distance_traveled = count2distance(enc.read());
    error = distance - distance_traveled;
    logDataPoint(runStartTime, distance_traveled, error, cruise_pwm);
    unsigned long lastLogTime = millis();

    // Phase 2: Reverse braking + crawl to target
    // - Reverse brake until speed drops below threshold
    // - Then crawl at constant speed to target
    // - Stall detection with kick as safety net
    constexpr unsigned long BRAKE_LOG_INTERVAL_MS = 20;
    constexpr unsigned long MAX_BRAKE_TIME_MS = 30000; // 30s timeout
    constexpr double TARGET_THRESHOLD_MM = 2.0;

    // Speed-based braking: brake until speed drops below this (mm per 20ms
    // loop)
    constexpr double CRAWL_SPEED_THRESHOLD =
        7.0; // ~350mm/s = transition to crawl with more momentum

    // Stall detection parameters
    constexpr unsigned long STALL_DETECT_MS = 150;
    constexpr double STALL_THRESHOLD_MM = 1.0;
    constexpr double KICK_PWM =
        100.0; // Full power kick to break static friction

    unsigned long brakeStartTime = millis();
    double lastStallCheckDistance = distance_traveled;
    unsigned long lastMovementTime = millis();

    // Speed tracking
    double lastSpeedCheckDistance = distance_traveled;
    unsigned long lastSpeedCheckTime = millis();
    double currentSpeed = 100.0;  // Start high, will be calculated
    bool crawlModeActive = false; // Latch: once slow enough, stay in crawl mode

    while (abs(error) > TARGET_THRESHOLD_MM) {
        // Safety timeout
        if ((millis() - brakeStartTime) > MAX_BRAKE_TIME_MS) {
            break;
        }

        distance_traveled = count2distance(enc.read());
        error = distance - distance_traveled;

        if (abs(error) <= TARGET_THRESHOLD_MM) {
            break;
        }

        unsigned long now = millis();
        double abs_error = abs(error);
        double output;

        // Check for movement (stall detection)
        if (abs(distance_traveled - lastStallCheckDistance) >
            STALL_THRESHOLD_MM) {
            lastStallCheckDistance = distance_traveled;
            lastMovementTime = now;
        }

        // Calculate speed (mm per 20ms interval)
        if ((now - lastSpeedCheckTime) >= 20) {
            currentSpeed = abs(distance_traveled - lastSpeedCheckDistance);
            lastSpeedCheckDistance = distance_traveled;
            lastSpeedCheckTime = now;

            // Latch crawl mode once speed drops - don't go back to braking
            if (currentSpeed <= CRAWL_SPEED_THRESHOLD) {
                crawlModeActive = true;
            }
        }

        uint8_t currentPhase;

        if (error < 0) {
            // OVERSHOOT: Just stop, don't reverse
            output = 0;
            currentPhase = PHASE_STOP;
            break; // Exit loop, we're done
        } else if (abs_error < crawl_start_mm || crawlModeActive) {
            // CRAWL PHASE: In crawl zone OR speed dropped (latched)
            if ((now - lastMovementTime) > STALL_DETECT_MS) {
                output = KICK_PWM; // Kick to unstick
                currentPhase = PHASE_KICK;
                if ((now - lastMovementTime) > (STALL_DETECT_MS + 30)) {
                    lastMovementTime = now;
                }
            } else {
                output = crawl_pwm;
                currentPhase = PHASE_CRAWL;
            }
        } else {
            // BRAKING PHASE: Speed still high, apply reverse braking
            output = -reverse_brake_pwm;
            currentPhase = PHASE_BRAKE;
        }

        // Log every 20ms
        if ((now - lastLogTime) >= BRAKE_LOG_INTERVAL_MS) {
            logDataPoint(runStartTime, distance_traveled, error, output,
                         currentSpeed, currentPhase);
            lastLogTime = now;
        }

        set_motor(output);
    }

    // Apply motor brake to hold position during EEPROM save
    brake_motor();

    // Measure final position
    double final_distance = count2distance(enc.read());
    double final_error = distance - final_distance;
    logDataPoint(runStartTime, final_distance, final_error, 0, 0, PHASE_STOP);

    // Calculate run summary
    unsigned long runDuration = millis() - runStartTime;
    uint16_t duration_ms = (uint16_t)min(runDuration, 65535UL);
    uint16_t measured_mm = (uint16_t)min(final_distance, 65535.0);
    uint16_t boost_duration = (uint16_t)min(boostDuration, 65535UL);
    uint16_t boost_iters = (uint16_t)min(boostIterations, 65535UL);
    uint16_t boost_dist = (uint16_t)min(boostDistance, 65535.0);

    // Save to EEPROM (takes ~3 seconds, brake stays on during this)
    saveRunToEEPROM(duration_ms, target_mm, measured_mm, boost_duration,
                    boost_iters, boost_dist);

    // Release brake after EEPROM save completes
    release_motor_brake();

    Serial.print(F("Run complete. Duration: "));
    Serial.print(duration_ms / 1000.0, 2);
    Serial.print(F(" s, Distance: "));
    Serial.print(measured_mm / 10.0);
    Serial.print(F(" cm, Log entries: "));
    Serial.print(logCount);
    Serial.print(F("/"));
    Serial.println(MAX_LOG_ENTRIES);
}

void set_motor(double value) {
    // Allow negative values for reverse braking
    // Clamp to cruise_pwm in both directions
    if (value > cruise_pwm) {
        value = cruise_pwm;
    } else if (value < -cruise_pwm) {
        value = -cruise_pwm;
    }

    // Convert to PWM
    int pwm = abs((int)value);

    // Set direction (forward or reverse for braking)
    if (value >= 0) {
        digitalWrite(DIR1, LOW);
        digitalWrite(DIR2, HIGH);
    } else {
        // Reverse direction for active braking
        digitalWrite(DIR1, HIGH);
        digitalWrite(DIR2, LOW);
    }

    // Set speed (single analogWrite call)
    analogWrite(MOTOR, pwm);
}

// Motor brake: Short the motor windings for active braking
// Keeps motor braked until release_motor_brake() is called
void brake_motor() {
    // Short motor by setting both direction pins to same state
    digitalWrite(DIR1, LOW);
    digitalWrite(DIR2, LOW);
    analogWrite(MOTOR, 0); // No PWM, just shorted
}

// Release motor brake (same as setting motor to 0)
void release_motor_brake() { set_motor(0); }

// Defining input and output for various parts
void setup() {
    Serial.begin(9600);
    pinMode(ENCA, INPUT);
    pinMode(ENCB, INPUT);
    pinMode(DIR1, OUTPUT);
    pinMode(DIR2, OUTPUT);
    pinMode(MOTOR, OUTPUT);
    pinMode(BUTTON, INPUT_PULLUP);
    pinMode(MOTOR_EN, OUTPUT);
    digitalWrite(MOTOR_EN, HIGH);  // Enable motor driver

    Serial.println(F("Nick EV Ready"));
    Serial.println(F("  Short press: Start run"));
    Serial.println(F("  Long press (3s): Dump logs & reset"));
}

// Button loop with long press detection
// Short press = run, Long press (3s) = dump logs and reset
void loop() {
    buttonState = digitalRead(BUTTON); // LOW when pressed (INPUT_PULLUP)

    // Button just pressed
    if (buttonState == LOW && lastButtonState == HIGH) {
        buttonPressStart = millis();
        buttonHandled = false;
    }

    // Button is being held
    if (buttonState == LOW && !buttonHandled) {
        unsigned long pressDuration = millis() - buttonPressStart;

        // Long press detected while still holding
        if (pressDuration >= LONG_PRESS_MS) {
            Serial.println(
                F("Long press detected - dumping logs from EEPROM..."));
            dumpLogsFromEEPROM();
            clearEEPROM();
            resetLogs();
            buttonHandled = true; // Prevent repeat triggers
        }
    }

    // Button just released (only process if not already handled as long press)
    if (buttonState == HIGH && lastButtonState == LOW && !buttonHandled) {
        unsigned long pressDuration = millis() - buttonPressStart;

        // Short press
        if (pressDuration >= DEBOUNCE_MS && pressDuration < LONG_PRESS_MS) {
            Serial.println(F("Short press - starting run..."));
            // Convert m + cm to mm for internal calculations (wheel_diameter
            // and range are in mm)
            run((target_distance_m * 1000.0) + (offset_cm * 10.0));
        }
    }

    lastButtonState = buttonState;
}
