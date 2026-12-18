#include <Arduino.h>

// =====================================================
// MOTOR CONTROL SYSTEM
// Arduino Nano / Uno - ATmega328P
// BTS7960 H-Bridge Motor Driver
// =====================================================


// =====================================================
// 1. PIN DEFINITIONS
// =====================================================

const byte IR_SENSOR = 2;

// Existing relay toggle buttons
const byte BUTTON1 = 3;
const byte BUTTON2 = 4;
const byte BUTTON3 = A2;

// Buzzer and relay outputs
const byte BUZZER = 5;
const byte RELAY4 = 6;
const byte RELAY2 = 7;
const byte RELAY3 = 8;

// BTS7960 PWM inputs
const byte RPWM = 9;
const byte LPWM = 10;

// Manual motor buttons
const byte FORWARD_BUTTON = 11;
const byte BACKWARD_BUTTON = 12;

// R_EN and L_EN -> logic 5V directly
// R_IS and L_IS -> not connected


// =====================================================
// 2. MOTOR SPEED SETTINGS
// PWM range: 0-255
// Required relationship: S1 > S3 > S2
// =====================================================

const int S1_PWM = 220;
const int S2_PWM = 150;
const int S3_PWM = 180;

const int RAMP_STEP = 2;
const unsigned long RAMP_INTERVAL = 10;

const unsigned long REVERSAL_PAUSE = 250;


// =====================================================
// 3. MOTOR STATE
// =====================================================

// 1 = forward, -1 = backward
int currentDirection = 1;
int pendingDirection = 1;

int currentPWM = 0;

bool directionChanging = false;

unsigned long directionPauseStart = 0;
unsigned long lastRampTime = 0;


// =====================================================
// 4. AUTOMATIC OPERATION TIMER
// =====================================================

const unsigned long SLOW_WARNING_TIME = 10000;
const unsigned long STOP_WARNING_TIME = 10000;

unsigned long noObjectStartTime = 0;
unsigned long pausedElapsed = 0;

bool operationStarted = false;
bool noObjectTimerStarted = false;
bool timerPaused = false;
bool manualActive = false;


// =====================================================
// 5. CONTINUOUS OBJECT-DETECTION TIMER
// =====================================================

const unsigned long OBJECT_STOP_TIME = 500;

unsigned long objectStartTime = 0;

bool objectTimerStarted = false;


// =====================================================
// 6. BUZZER SETTINGS
// =====================================================

// 0 = OFF, 1 = SLOW, 2 = FAST

const unsigned int SIREN_TONE = 1500;

const unsigned long SLOW_BEEP_ON = 400;
const unsigned long SLOW_BEEP_OFF = 1200;

const unsigned long FAST_BEEP_ON = 150;
const unsigned long FAST_BEEP_OFF = 150;

int warningMode = 0;

unsigned long buzzerCycleStart = 0;
bool buzzerIsOn = false;


// =====================================================
// 7. RELAY STATES
// =====================================================

bool relay2State = false;
bool relay3State = false;
bool relay4State = false;


// =====================================================
// 8. RELAY BUTTON DEBOUNCE
// =====================================================

const unsigned long DEBOUNCE_TIME = 50;

bool lastButton1State = HIGH;
bool lastButton2State = HIGH;
bool lastButton3State = HIGH;

unsigned long lastButton1Time = 0;
unsigned long lastButton2Time = 0;
unsigned long lastButton3Time = 0;


// =====================================================
// 9. SETUP
// =====================================================

void setup() {

  Serial.begin(9600);

  pinMode(IR_SENSOR, INPUT);

  pinMode(BUTTON1, INPUT_PULLUP);
  pinMode(BUTTON2, INPUT_PULLUP);
  pinMode(BUTTON3, INPUT_PULLUP);

  pinMode(FORWARD_BUTTON, INPUT_PULLUP);
  pinMode(BACKWARD_BUTTON, INPUT_PULLUP);

  pinMode(RELAY2, OUTPUT);
  pinMode(RELAY3, OUTPUT);
  pinMode(RELAY4, OUTPUT);

  pinMode(BUZZER, OUTPUT);

  pinMode(RPWM, OUTPUT);
  pinMode(LPWM, OUTPUT);

  // Active-LOW relays: HIGH = OFF
  digitalWrite(RELAY2, HIGH);
  digitalWrite(RELAY3, HIGH);
  digitalWrite(RELAY4, HIGH);

  // Start with zero motor PWM
  analogWrite(RPWM, 0);
  analogWrite(LPWM, 0);

  noTone(BUZZER);

  // R_EN and L_EN are permanently connected
  // to the BTS7960 logic 5V supply.

  currentPWM = 0;
  currentDirection = 1;
  pendingDirection = 1;

  lastRampTime = millis();

  Serial.println(F("Motor controller ready."));
  Serial.println(F("Hold one direction button for startup manual movement."));
  Serial.println(F("Hold both buttons to start automatic operation."));
}


// =====================================================
// 10. MAIN LOOP
// =====================================================

void loop() {

  unsigned long now = millis();

  int irState = digitalRead(IR_SENSOR);

  bool forwardPressed =
      (digitalRead(FORWARD_BUTTON) == LOW);

  bool backwardPressed =
      (digitalRead(BACKWARD_BUTTON) == LOW);

  int requestedDirection = 1;
  int requestedPWM = 0;
  int buzzerRequest = 0;


  // ===================================================
  // 11. BEFORE AUTOMATIC OPERATION STARTS
  // ===================================================

  if (!operationStarted) {

    buzzerRequest = 0;

    // Holding both buttons starts automatic operation
    if (forwardPressed && backwardPressed) {

      operationStarted = true;

      noObjectTimerStarted = false;
      timerPaused = false;
      pausedElapsed = 0;

      objectTimerStarted = false;
      manualActive = false;

      Serial.println(F("Automatic operation started."));
    }

    else {

      // Startup manual movement is allowed only
      // when the IR sensor reports no object.
      if (irState == HIGH) {

        if (forwardPressed && !backwardPressed) {

          requestedDirection = 1;
          requestedPWM = S3_PWM;
        }

        else if (backwardPressed && !forwardPressed) {

          requestedDirection = -1;
          requestedPWM = S3_PWM;
        }
      }
    }
  }


  // ===================================================
  // 12. AUTOMATIC OPERATION
  // ===================================================

  if (operationStarted) {

    // -------------------------------------------------
    // IR LOW = OBJECT DETECTED
    // -------------------------------------------------

    if (irState == LOW) {

      // Object detection overrides manual movement
      manualActive = false;

      // Discard saved no-object timer
      noObjectTimerStarted = false;
      timerPaused = false;
      pausedElapsed = 0;
      noObjectStartTime = 0;

      // Start the continuous-object timer
      if (!objectTimerStarted) {

        objectStartTime = now;
        objectTimerStarted = true;
      }

      unsigned long objectDuration =
          now - objectStartTime;


      // -----------------------------------------------
      // OBJECT PRESENT FOR LESS THAN 3 SECONDS
      // -----------------------------------------------

      if (objectDuration < OBJECT_STOP_TIME) {

        // Continue forward at S2
        requestedDirection = 1;
        requestedPWM = S2_PWM;

        buzzerRequest = 0;
      }


      // -----------------------------------------------
      // OBJECT PRESENT FOR 3 SECONDS OR LONGER
      // -----------------------------------------------

      else {

        // Decelerate smoothly to zero
        requestedDirection = 1;
        requestedPWM = 0;

        // Slow warning continues while object remains
        buzzerRequest = 1;
      }
    }


    // -------------------------------------------------
    // IR HIGH = NO OBJECT DETECTED
    // -------------------------------------------------

    else {

      // Object has disappeared.
      // Reset the object timer.
      objectTimerStarted = false;
      objectStartTime = 0;

      // Start a fresh no-object timer if necessary
      if (!noObjectTimerStarted) {

        noObjectStartTime = now;
        noObjectTimerStarted = true;

        timerPaused = false;
        pausedElapsed = 0;
      }

      unsigned long elapsed;

      if (timerPaused) {

        elapsed = pausedElapsed;
      }

      else {

        elapsed = now - noObjectStartTime;
      }


      // -----------------------------------------------
      // STAGE 1: FIRST 5 SECONDS
      // -----------------------------------------------

      if (elapsed < SLOW_WARNING_TIME) {

        requestedDirection = 1;
        requestedPWM = S1_PWM;

        buzzerRequest = 0;
      }


      // -----------------------------------------------
      // STAGE 2: 5 TO 10 SECONDS
      // -----------------------------------------------

      else if (elapsed < STOP_WARNING_TIME) {

        requestedDirection = 1;
        requestedPWM = S2_PWM;

        buzzerRequest = 1;
      }


      // -----------------------------------------------
      // STAGE 3: 10 SECONDS OR LONGER
      // -----------------------------------------------

      else {

        requestedDirection = 1;
        requestedPWM = 0;

        buzzerRequest = 2;
      }


      // -----------------------------------------------
      // MANUAL OVERRIDE AFTER 5 SECONDS
      // -----------------------------------------------

      bool manualWindowOpen =
          (elapsed >= SLOW_WARNING_TIME);

      bool exactlyOneButtonPressed =
          (forwardPressed != backwardPressed);

      if (manualWindowOpen) {

        // Start manual control and pause timer
        if (!manualActive && exactlyOneButtonPressed) {

          manualActive = true;

          timerPaused = true;
          pausedElapsed = elapsed;

          Serial.println(F("Manual override active."));
        }


        // Forward or backward while a single button
        // remains pressed
        if (manualActive && exactlyOneButtonPressed) {

          if (forwardPressed) {

            requestedDirection = 1;
          }

          else {

            requestedDirection = -1;
          }

          requestedPWM = S3_PWM;
        }


        // Both buttons pressed during automatic mode:
        // cancel manual override.
        if (manualActive &&
            forwardPressed &&
            backwardPressed) {

          manualActive = false;
          timerPaused = false;

          noObjectStartTime = now - pausedElapsed;

          Serial.println(F("Manual override cancelled."));
        }

        // Both buttons released:
        // return to automatic operation.
        else if (manualActive &&
                 !forwardPressed &&
                 !backwardPressed) {

          manualActive = false;
          timerPaused = false;

          noObjectStartTime = now - pausedElapsed;

          Serial.println(F("Automatic operation resumed."));
        }
      }
    }
  }


  // ===================================================
  // 13. UPDATE WARNING BUZZER
  // ===================================================

  updateWarningBuzzer(buzzerRequest);


  // ===================================================
  // 14. UPDATE MOTOR
  // ===================================================

  updateMotor(requestedDirection, requestedPWM);


  // ===================================================
  // 15. EXISTING BUTTON 1 - RELAY 2
  // ===================================================

  bool button1State = digitalRead(BUTTON1);

  if (button1State == LOW &&
      lastButton1State == HIGH &&
      now - lastButton1Time > DEBOUNCE_TIME) {

    relay2State = !relay2State;

    digitalWrite(RELAY2, relay2State ? LOW : HIGH);

    lastButton1Time = now;
  }

  lastButton1State = button1State;


  // ===================================================
  // 16. EXISTING BUTTON 2 - RELAY 3
  // ===================================================

  bool button2State = digitalRead(BUTTON2);

  if (button2State == LOW &&
      lastButton2State == HIGH &&
      now - lastButton2Time > DEBOUNCE_TIME) {

    relay3State = !relay3State;

    digitalWrite(RELAY3, relay3State ? LOW : HIGH);

    lastButton2Time = now;
  }

  lastButton2State = button2State;


  // ===================================================
  // 17. EXISTING BUTTON 3 - RELAY 4
  // ===================================================

  bool button3State = digitalRead(BUTTON3);

  if (button3State == LOW &&
      lastButton3State == HIGH &&
      now - lastButton3Time > DEBOUNCE_TIME) {

    relay4State = !relay4State;

    digitalWrite(RELAY4, relay4State ? LOW : HIGH);

    lastButton3Time = now;
  }

  lastButton3State = button3State;
}


// =====================================================
// 18. MOTOR CONTROL FUNCTION
// direction: 1 = FORWARD, -1 = BACKWARD
// speed: 0-255
// =====================================================

void updateMotor(int requestedDirection, int requestedSpeed) {

  unsigned long now = millis();

  requestedSpeed = constrain(requestedSpeed, 0, 255);


  // -----------------------------------------------
  // ZERO SPEED: RAMP DOWN WITHOUT REVERSING
  // -----------------------------------------------

  if (requestedSpeed == 0) {

    directionChanging = false;
    directionPauseStart = 0;

    pendingDirection = currentDirection;
  }


  // -----------------------------------------------
  // DIRECTION CHANGE REQUEST
  // -----------------------------------------------

  else if (requestedDirection != currentDirection) {

    if (!directionChanging) {

      directionChanging = true;
      pendingDirection = requestedDirection;

      directionPauseStart = 0;
    }

    if (pendingDirection != requestedDirection) {

      pendingDirection = requestedDirection;
      directionPauseStart = 0;
    }
  }

  else {

    directionChanging = false;
    directionPauseStart = 0;

    pendingDirection = currentDirection;
  }


  // -----------------------------------------------
  // SMOOTH ACCELERATION / DECELERATION
  // -----------------------------------------------

  if (now - lastRampTime >= RAMP_INTERVAL) {

    lastRampTime = now;

    int effectiveTarget = requestedSpeed;

    // Ramp down before changing direction
    if (directionChanging) {

      effectiveTarget = 0;
    }

    if (currentPWM < effectiveTarget) {

      currentPWM += RAMP_STEP;

      if (currentPWM > effectiveTarget) {

        currentPWM = effectiveTarget;
      }
    }

    else if (currentPWM > effectiveTarget) {

      currentPWM -= RAMP_STEP;

      if (currentPWM < effectiveTarget) {

        currentPWM = effectiveTarget;
      }
    }
  }


  // -----------------------------------------------
  // WAIT BEFORE REVERSING
  // -----------------------------------------------

  if (directionChanging && currentPWM == 0) {

    if (directionPauseStart == 0) {

      directionPauseStart = now;
    }

    else if (now - directionPauseStart >= REVERSAL_PAUSE) {

      currentDirection = pendingDirection;

      directionChanging = false;
      directionPauseStart = 0;
    }
  }


  // -----------------------------------------------
  // BTS7960 PWM OUTPUT
  // -----------------------------------------------

  if (currentDirection == 1) {

    analogWrite(RPWM, currentPWM);
    analogWrite(LPWM, 0);
  }

  else {

    analogWrite(RPWM, 0);
    analogWrite(LPWM, currentPWM);
  }
}


// =====================================================
// 19. BUZZER CONTROLLER
// mode 0 = OFF
// mode 1 = SLOW
// mode 2 = FAST
// =====================================================

void updateWarningBuzzer(int mode) {

  unsigned long now = millis();

  // Reset the beep cycle when mode changes
  if (mode != warningMode) {

    warningMode = mode;
    buzzerCycleStart = now;

    noTone(BUZZER);
    buzzerIsOn = false;
  }


  // -----------------------------------------------
  // BUZZER OFF
  // -----------------------------------------------

  if (mode == 0) {

    if (buzzerIsOn) {

      noTone(BUZZER);
      buzzerIsOn = false;
    }

    return;
  }


  // -----------------------------------------------
  // SELECT BEEP TIMINGS
  // -----------------------------------------------

  unsigned long beepOnTime;
  unsigned long beepOffTime;

  if (mode == 1) {

    beepOnTime = SLOW_BEEP_ON;
    beepOffTime = SLOW_BEEP_OFF;
  }

  else {

    beepOnTime = FAST_BEEP_ON;
    beepOffTime = FAST_BEEP_OFF;
  }


  // -----------------------------------------------
  // GENERATE BEEP PATTERN
  // -----------------------------------------------

  unsigned long cycleDuration =
      beepOnTime + beepOffTime;

  unsigned long cyclePosition =
      (now - buzzerCycleStart) % cycleDuration;

  bool shouldBeep =
      (cyclePosition < beepOnTime);


  if (shouldBeep && !buzzerIsOn) {

    tone(BUZZER, SIREN_TONE);
    buzzerIsOn = true;
  }

  else if (!shouldBeep && buzzerIsOn) {

    noTone(BUZZER);
    buzzerIsOn = false;
  }
}
