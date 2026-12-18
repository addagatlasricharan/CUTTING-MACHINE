#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <Keypad.h>
#include <AccelStepper.h>

// ======================================================
// CLOTH CUTTING MACHINE
// ======================================================

// LCD
LiquidCrystal_I2C lcd(0x27, 16, 2);

// MOTOR DRIVER
#define STEP_PIN 3
#define DIR_PIN  4
#define EN_PIN   5

AccelStepper stepper(AccelStepper::DRIVER, STEP_PIN, DIR_PIN);

// IR SENSOR
#define IR_SENSOR_PIN 10
const unsigned long IR_DEBOUNCE_MS    = 10;
const unsigned long BLADE_UP_DELAY_MS = 500; // 0.5 sec delay after blade goes UP

// KEYPAD: 4 ROWS x 3 COLUMNS
const byte ROWS = 4;
const byte COLS = 3;

char keys[ROWS][COLS] = {
  {'7', '8', '9'},
  {'4', '5', '6'},
  {'1', '2', '3'},
  {'*', '0', '#'}
};

byte rowPins[ROWS] = {8, 7, 6, 9};
byte colPins[COLS] = {A0, A1, A2};

Keypad keypad = Keypad(makeKeymap(keys), rowPins, colPins, ROWS, COLS);

// MOTOR SETTINGS
// Note: Spec lists 1100 / 9000; kept 700 / 6000 from existing sketch.
const int   stepsPerTurn      = 400;
const float MM_PER_TURN       = 11.75f;
const float MAX_SPEED         = 700.0f;
const float ACCEL             = 6000.0f;
const float MANUAL_FEED_SPEED = 200.0f;

// INPUT LIMITS (16x2 LCD & precision safe)
const byte MAX_LEN_CHARS   = 10;
const byte MAX_SHEET_CHARS = 7;

// MACHINE STATE MACHINE
enum MachineState {
  STATE_ENTER_LENGTH,
  STATE_ENTER_SHEETS,
  STATE_MANUAL_FEED,
  STATE_READY,
  STATE_WAIT_START_BLADE_UP,
  STATE_FEEDING,
  STATE_WAIT_BLADE_DOWN,
  STATE_WAIT_BLADE_UP,
  STATE_POST_BLADE_DELAY,
  STATE_PAUSED
};

MachineState state           = STATE_ENTER_LENGTH;
MachineState pausedFromState = STATE_WAIT_BLADE_DOWN;

// MACHINE VARIABLES
float bagLength      = 0.0f;
float turns          = 0.0f;
long  moveSteps      = 0;

long  repeatCount    = 0;
long  remainingCount = 0;
long  currentSheet   = 0;

bool  pauseRequested = false;
bool  feedForward    = false;
bool  feedBackward   = false;

String inputBuffer = "";
String lengthStr   = "";
String sheetsStr   = "";

// LCD REFRESH FLAGS
bool displayDirty    = true;
bool forceFullRedraw = true;

// STAR TAP/HOLD
bool starHoldHandled = false;

// IR DEBOUNCE & POST-BLADE DELAY STATE
bool          irStableState       = HIGH;
bool          irLastRaw           = HIGH;
unsigned long irLastChangeMs      = 0;
unsigned long bladeUpDelayStartMs = 0;

// ======================================================
// FUNCTION PROTOTYPES
// ======================================================
void updateIrSensor();
void handleStarEvent(KeyState kstate);
void handleKeyPress(char key);
void startNextSheet();
void enterPaused(MachineState resumeState);
void setState(MachineState nextState);
void updateDisplay();
void printPaddedRow(byte row, const String &text);
void showInvalidMessage(const char *msg);
void resetMachine();

// ======================================================
// SETUP
// ======================================================
void setup() {
  pinMode(IR_SENSOR_PIN, INPUT_PULLUP);
  bool initialIr = digitalRead(IR_SENSOR_PIN);
  irStableState  = initialIr;
  irLastRaw      = initialIr;
  irLastChangeMs = millis();

  inputBuffer.reserve(16);
  lengthStr.reserve(16);
  sheetsStr.reserve(16);

  lcd.init();
  lcd.backlight();

  stepper.setEnablePin(EN_PIN);
  stepper.setPinsInverted(false, false, true);
  stepper.enableOutputs();

  stepper.setMaxSpeed(MAX_SPEED);
  stepper.setAcceleration(ACCEL);

  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print(" CLOTH CUTTING  ");
  lcd.setCursor(0, 1);
  lcd.print("    MACHINE     ");
  delay(2000);
  lcd.clear();

  setState(STATE_ENTER_LENGTH);
}

// ======================================================
// LOOP
// ======================================================
void loop() {
  updateIrSensor();

  // Process discrete key transitions exactly once per event
  if (keypad.getKeys()) {
    for (byte i = 0; i < LIST_MAX; i++) {
      if (!keypad.key[i].stateChanged) {
        continue;
      }

      char     k      = keypad.key[i].kchar;
      KeyState kstate = keypad.key[i].kstate;

      if (k == '*') {
        handleStarEvent(kstate);
      } else if (kstate == PRESSED) {
        handleKeyPress(k);
      }
    }
  }

  // Manual feed active while held in MANUAL_FEED or PAUSED
  if (state == STATE_MANUAL_FEED || state == STATE_PAUSED) {
    feedForward  = false;
    feedBackward = false;

    for (byte i = 0; i < LIST_MAX; i++) {
      if (keypad.key[i].kchar == '2' &&
          (keypad.key[i].kstate == PRESSED || keypad.key[i].kstate == HOLD)) {
        feedForward = true;
      }
      if (keypad.key[i].kchar == '8' &&
          (keypad.key[i].kstate == PRESSED || keypad.key[i].kstate == HOLD)) {
        feedBackward = true;
      }
    }

    if (feedForward && !feedBackward) {
      stepper.setSpeed(-MANUAL_FEED_SPEED);
      stepper.runSpeed();
    } else if (feedBackward && !feedForward) {
      stepper.setSpeed(MANUAL_FEED_SPEED);
      stepper.runSpeed();
    }
  } else {
    feedForward  = false;
    feedBackward = false;
  }

  // Automatic production state machine
  switch (state) {
    case STATE_WAIT_START_BLADE_UP:
      // Wait for blade UP (HIGH), then wait 0.5 s before Sheet 1
      if (irStableState) {
        bladeUpDelayStartMs = millis();
        setState(STATE_POST_BLADE_DELAY);
      }
      break;

    case STATE_FEEDING:
      // Ignore IR sensor completely until the full sheet is fed
      stepper.run();
      if (stepper.distanceToGo() == 0) {
        if (pauseRequested) {
          pauseRequested = false;
          enterPaused(STATE_WAIT_BLADE_DOWN);
        } else {
          setState(STATE_WAIT_BLADE_DOWN);
        }
      }
      break;

    case STATE_WAIT_BLADE_DOWN:
      // Wait for blade DOWN (LOW) after full feed completes
      if (!irStableState) {
        remainingCount--;
        setState(STATE_WAIT_BLADE_UP);
      }
      break;

    case STATE_WAIT_BLADE_UP:
      // Wait for blade UP (HIGH), then wait 0.5 s before starting next sheet
      if (irStableState) {
        if (remainingCount > 0) {
          bladeUpDelayStartMs = millis();
          setState(STATE_POST_BLADE_DELAY);
        } else {
          lcd.clear();
          lcd.setCursor(0, 0);
          lcd.print("   JOB DONE!    ");
          delay(2000);
          resetMachine();
        }
      }
      break;

    case STATE_POST_BLADE_DELAY:
      // Wait 0.5 s with blade UP (HIGH) before starting actual feed
      if (!irStableState) {
        setState(currentSheet == 0 ? STATE_WAIT_START_BLADE_UP : STATE_WAIT_BLADE_UP);
      } else if ((millis() - bladeUpDelayStartMs) >= BLADE_UP_DELAY_MS) {
        startNextSheet();
      }
      break;

    default:
      break;
  }

  updateDisplay();
}

// ======================================================
// NON-BLOCKING IR DEBOUNCE
// ======================================================
void updateIrSensor() {
  bool raw = digitalRead(IR_SENSOR_PIN);
  unsigned long now = millis();

  if (raw != irLastRaw) {
    irLastRaw      = raw;
    irLastChangeMs = now;
  }

  if ((now - irLastChangeMs) >= IR_DEBOUNCE_MS) {
    irStableState = raw;
  }
}

// ======================================================
// STAR (*) TAP / HOLD HANDLER
// ======================================================
void handleStarEvent(KeyState kstate) {
  if (kstate == PRESSED) {
    starHoldHandled = false;
    return;
  }

  if (kstate == HOLD && !starHoldHandled) {
    starHoldHandled = true;

    if (state == STATE_ENTER_LENGTH) {
      if (inputBuffer.length() > 0) {
        inputBuffer.remove(inputBuffer.length() - 1);
        displayDirty = true;
      }
    } else if (state == STATE_ENTER_SHEETS) {
      if (inputBuffer.length() > 0) {
        inputBuffer.remove(inputBuffer.length() - 1);
        displayDirty = true;
      } else {
        inputBuffer = lengthStr;
        setState(STATE_ENTER_LENGTH);
      }
    } else if (state == STATE_MANUAL_FEED) {
      feedForward  = false;
      feedBackward = false;
      stepper.setCurrentPosition(stepper.currentPosition());
      inputBuffer = sheetsStr;
      setState(STATE_ENTER_SHEETS);
    } else if (state == STATE_READY || state == STATE_PAUSED) {
      resetMachine();
    }
    return;
  }

  if (kstate == RELEASED) {
    if (!starHoldHandled && state == STATE_ENTER_LENGTH) {
      if (inputBuffer.indexOf('.') == -1 && inputBuffer.length() < MAX_LEN_CHARS) {
        if (inputBuffer.length() == 0) {
          inputBuffer = "0.";
        } else {
          inputBuffer += '.';
        }
        displayDirty = true;
      }
    }
    starHoldHandled = false;
  }
}

// ======================================================
// DISCRETE KEY PRESS HANDLER (0-9, #)
// ======================================================
void handleKeyPress(char key) {
  // PAUSE / RESUME WITH '0'
  if (key == '0') {
    if (state == STATE_FEEDING) {
      if (!pauseRequested) {
        pauseRequested = true;
        displayDirty   = true;
      }
      return;
    }

    if (state == STATE_WAIT_BLADE_DOWN ||
        state == STATE_WAIT_BLADE_UP ||
        state == STATE_WAIT_START_BLADE_UP ||
        state == STATE_POST_BLADE_DELAY) {
      enterPaused(state);
      return;
    }

    if (state == STATE_PAUSED) {
      feedForward  = false;
      feedBackward = false;
      stepper.setCurrentPosition(stepper.currentPosition());
      if (pausedFromState == STATE_POST_BLADE_DELAY) {
        bladeUpDelayStartMs = millis();
      }
      setState(pausedFromState);
      return;
    }
  }

  // Ignore manual feed keys here; handled continuously in loop()
  if ((state == STATE_MANUAL_FEED || state == STATE_PAUSED) &&
      (key == '2' || key == '8')) {
    return;
  }

  // NUMERIC INPUT
  if (key >= '0' && key <= '9') {
    if (state == STATE_ENTER_LENGTH && inputBuffer.length() < MAX_LEN_CHARS) {
      inputBuffer += key;
      displayDirty = true;
    } else if (state == STATE_ENTER_SHEETS && inputBuffer.length() < MAX_SHEET_CHARS) {
      inputBuffer += key;
      displayDirty = true;
    }
    return;
  }

  // CONFIRM / START WITH '#'
  if (key == '#') {
    if (state == STATE_ENTER_LENGTH) {
      float len   = inputBuffer.toFloat();
      long  steps = (long)((len / MM_PER_TURN) * stepsPerTurn + 0.5f);

      if (inputBuffer.length() == 0 || len <= 0.0f || steps <= 0) {
        showInvalidMessage("INVALID LENGTH");
        return;
      }

      bagLength   = len;
      turns       = len / MM_PER_TURN;
      moveSteps   = steps;
      lengthStr   = inputBuffer;
      inputBuffer = sheetsStr;
      setState(STATE_ENTER_SHEETS);
      return;
    }

    if (state == STATE_ENTER_SHEETS) {
      long cnt = inputBuffer.toInt();

      if (inputBuffer.length() == 0 || cnt <= 0) {
        showInvalidMessage("INVALID SHEETS");
        return;
      }

      repeatCount = cnt;
      sheetsStr   = inputBuffer;
      inputBuffer = "";
      setState(STATE_MANUAL_FEED);
      return;
    }

    if (state == STATE_MANUAL_FEED) {
      feedForward  = false;
      feedBackward = false;
      stepper.setCurrentPosition(stepper.currentPosition());
      setState(STATE_READY);
      return;
    }

    if (state == STATE_READY) {
      if (bagLength <= 0.0f || moveSteps <= 0 || repeatCount <= 0) {
        showInvalidMessage("INVALID SETTINGS");
        return;
      }

      remainingCount = repeatCount;
      currentSheet   = 0;
      pauseRequested = false;

      if (irStableState) {
        startNextSheet();
      } else {
        setState(STATE_WAIT_START_BLADE_UP);
      }
      return;
    }
  }
}

// ======================================================
// START NEXT CUTTING CYCLE
// ======================================================
void startNextSheet() {
  currentSheet = repeatCount - remainingCount + 1;
  stepper.setCurrentPosition(0); // Reset _speed=0 and _n=0 cleanly
  stepper.moveTo(-moveSteps);
  setState(STATE_FEEDING);
}

// ======================================================
// ENTER PAUSED STATE
// ======================================================
void enterPaused(MachineState resumeState) {
  pausedFromState = resumeState;
  stepper.setCurrentPosition(stepper.currentPosition());
  setState(STATE_PAUSED);
}

// ======================================================
// STATE & LCD HELPERS
// ======================================================
void setState(MachineState nextState) {
  if (state != nextState) {
    state           = nextState;
    forceFullRedraw = true;
  }
  displayDirty = true;
}

void printPaddedRow(byte row, const String &text) {
  lcd.setCursor(0, row);
  byte len = text.length();
  for (byte i = 0; i < 16; i++) {
    lcd.print(i < len ? text[i] : ' ');
  }
}

void showInvalidMessage(const char *msg) {
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print(msg);
  delay(1200);
  forceFullRedraw = true;
  displayDirty    = true;
}

void updateDisplay() {
  if (!displayDirty) {
    return;
  }
  displayDirty = false;

  // Fast row-1-only updates to avoid LCD flicker and motor pauses
  if (!forceFullRedraw) {
    if (state == STATE_ENTER_LENGTH || state == STATE_ENTER_SHEETS) {
      printPaddedRow(1, inputBuffer);
      return;
    }
    if (state == STATE_FEEDING) {
      printPaddedRow(1, pauseRequested ? "PAUSE PENDING..." : "");
      return;
    }
  }

  forceFullRedraw = false;
  lcd.clear();

  switch (state) {
    case STATE_ENTER_LENGTH:
      lcd.setCursor(0, 0);
      lcd.print("ENTER LENGTH(mm)");
      printPaddedRow(1, inputBuffer);
      break;

    case STATE_ENTER_SHEETS:
      lcd.setCursor(0, 0);
      lcd.print("NO OF SHEETS");
      printPaddedRow(1, inputBuffer);
      break;

    case STATE_MANUAL_FEED:
      lcd.setCursor(0, 0);
      lcd.print("2=FORWARD 8=BACK");
      lcd.setCursor(0, 1);
      lcd.print("#=OK  *HOLD=BACK");
      break;

    case STATE_READY:
      lcd.setCursor(0, 0);
      lcd.print("#=START");
      lcd.setCursor(0, 1);
      lcd.print("* HOLD=CANCEL");
      break;

    case STATE_WAIT_START_BLADE_UP:
      lcd.setCursor(0, 0);
      lcd.print("JOB STARTING");
      lcd.setCursor(0, 1);
      lcd.print("WAIT BLADE UP...");
      break;

    case STATE_FEEDING:
      lcd.setCursor(0, 0);
      lcd.print("SHEET ");
      lcd.print(currentSheet);
      lcd.print("/");
      lcd.print(repeatCount);
      if (pauseRequested) {
        lcd.setCursor(0, 1);
        lcd.print("PAUSE PENDING...");
      }
      break;

    case STATE_WAIT_BLADE_DOWN:
      lcd.setCursor(0, 0);
      lcd.print("SHEET ");
      lcd.print(currentSheet);
      lcd.print("/");
      lcd.print(repeatCount);
      lcd.setCursor(0, 1);
      lcd.print("WAITING BLADE...");
      break;

    case STATE_WAIT_BLADE_UP:
      lcd.setCursor(0, 0);
      lcd.print("SHEET ");
      lcd.print(currentSheet);
      lcd.print("/");
      lcd.print(repeatCount);
      lcd.setCursor(0, 1);
      lcd.print("WAIT BLADE UP...");
      break;

    case STATE_POST_BLADE_DELAY:
      lcd.setCursor(0, 0);
      if (currentSheet == 0) {
        lcd.print("JOB STARTING");
      } else {
        lcd.print("SHEET ");
        lcd.print(currentSheet);
        lcd.print("/");
        lcd.print(repeatCount);
      }
      lcd.setCursor(0, 1);
      lcd.print("STARTING NEXT...");
      break;

    case STATE_PAUSED:
      lcd.setCursor(0, 0);
      lcd.print("PAUSED 2=FW 8=BK");
      lcd.setCursor(0, 1);
      lcd.print("0=RESUME *H=QUIT");
      break;
  }
}

// ======================================================
// RESET MACHINE
// ======================================================
void resetMachine() {
  pauseRequested      = false;
  feedForward         = false;
  feedBackward        = false;
  bladeUpDelayStartMs = 0;

  inputBuffer         = "";
  lengthStr           = "";
  sheetsStr           = "";

  bagLength           = 0.0f;
  turns               = 0.0f;
  moveSteps           = 0;
  repeatCount         = 0;
  remainingCount      = 0;
  currentSheet        = 0;

  starHoldHandled     = false;
  pausedFromState     = STATE_WAIT_BLADE_DOWN;

  stepper.setCurrentPosition(stepper.currentPosition());
  forceFullRedraw = true;
  setState(STATE_ENTER_LENGTH);
}
