<div align="center">

# Automated Non-Woven Cloth Cutting Machine

**Dual-Controller Arduino Automation Firmware for Non-Woven Bag Manufacturing**

![Platform](https://img.shields.io/badge/Platform-Arduino_Uno_/_Nano_(ATmega328P)-00979D?style=for-the-badge&logo=arduino&logoColor=white)
![Stepper](https://img.shields.io/badge/Feed_Drive-NEMA_34_Stepper_(48V_7.2A)-1D4ED8?style=for-the-badge)
![H-Bridge](https://img.shields.io/badge/Roll_Unwinder-BTS7960_H--Bridge-7C3AED?style=for-the-badge)
![Display](https://img.shields.io/badge/UI-16x2_I2C_LCD_+_4x3_Keypad-059669?style=for-the-badge)
![Language](https://img.shields.io/badge/Firmware-C++_/_AccelStepper-D97706?style=for-the-badge)

</div>

---

## Table of Contents

- [System Overview & Architecture](#system-overview--architecture)
- [Part 1: Main Cloth Cutting Controller (`cloth_cutting_machine.ino`)](#part-1-main-cloth-cutting-controller)
  - [Hardware & Pinout](#hardware--pinout)
  - [Cutting Controller State Machine Flowchart](#cutting-controller-state-machine-flowchart)
  - [Sequence of Operations (Normal Cut & Mid-Feed Pause)](#sequence-of-operations-normal-cut--mid-feed-pause)
  - [Keypad Controls & Calibration](#keypad-controls--calibration)
- [Part 2: Cloth Roll Feeder Supplement (`cloth_roll_feeder.ino`)](#part-2-cloth-roll-feeder-supplement)
  - [Hardware & Pinout (Roll Feeder)](#hardware--pinout-roll-feeder)
  - [Roll Feeder Control Flowchart](#roll-feeder-control-flowchart)
  - [Motor Ramp & Relay Sequence](#motor-ramp--relay-sequence)
- [Electrical Safety & EMI Protection Guide](#electrical-safety--emi-protection-guide)

---

## System Overview & Architecture

This repository contains the complete firmware for a two-stage non-woven bag cutting line:

1. **[`cloth_roll_feeder/cloth_roll_feeder.ino`](cloth_roll_feeder/cloth_roll_feeder.ino)** — Continuously unwinds the heavy non-woven cloth roll into a tension-free slack loop ahead of the cutter using a DC motor driven by a **BTS7960 H-bridge** and monitored by an **IR loop sensor**.
2. **[`cloth_cutting_machine/cloth_cutting_machine.ino`](cloth_cutting_machine/cloth_cutting_machine.ino)** — Pulls exact bag lengths from the slack loop using a **NEMA 34 stepper motor** (`AccelStepper`), synchronizes with the **cutting blade IR sensor** (`D10`), and provides a **16×2 I2C LCD + 4×3 keypad** operator interface.

```mermaid
flowchart LR
    subgraph S1["STAGE 1: Cloth Roll Unwinder (Uno / Nano)"]
        direction TB
        R_BTN["Manual / Auto Buttons (D11, D12)"] --> R_MCU["Roll Feeder MCU"]
        R_IR["IR Loop Sensor (D2)"] --> R_MCU
        R_REL_BTN["Relay Toggle Buttons (D3, D4, A2)"] --> R_MCU
        R_MCU --> R_DRV["BTS7960 Driver (RPWM D9 / LPWM D10)"]
        R_MCU --> R_BUZ["Warning Buzzer (D5)"]
        R_MCU --> R_REL["Active-LOW Relays 2-4 (D7, D8, D6)"]
        R_DRV --> R_MTR["DC Roll Unwind Motor"]
    end

    LOOP["Non-Woven Cloth Slack Loop"]

    subgraph S2["STAGE 2: Length Indexer & Blade Sync (Uno R3)"]
        direction TB
        C_KEY["4x3 Matrix Keypad (D6-D9, A0-A2)"] --> C_MCU["Cutting Controller MCU"]
        C_IR["Blade IR Sensor (D10)"] --> C_MCU
        C_MCU --> C_LCD["16x2 I2C LCD 0x27 (A4, A5)"]
        C_MCU --> C_DRV["Stepper Driver (STEP D3 / DIR D4 / EN D5)"]
        C_DRV --> C_MTR["NEMA 34 Stepper (48V 7.2A)"]
        C_MTR --> BLADE["External Cutting Blade Mechanism"]
        BLADE -.->|"Blade UP=HIGH / DOWN=LOW"| C_IR
    end

    R_MTR -->|"Feeds Roll"| LOOP
    LOOP -->|"Pulls Sheet Length"| C_MTR

    classDef feeder fill:#312e81,stroke:#818cf8,color:#ffffff,stroke-width:2px
    classDef buffer fill:#065f46,stroke:#34d399,color:#ffffff,stroke-width:2px
    classDef cutter fill:#1e3a8a,stroke:#60a5fa,color:#ffffff,stroke-width:2px
    classDef power fill:#7c2d12,stroke:#fb923c,color:#ffffff,stroke-width:2px

    class R_BTN,R_IR,R_REL_BTN,R_MCU,R_BUZ,R_REL feeder
    class LOOP buffer
    class C_KEY,C_IR,C_MCU,C_LCD cutter
    class R_DRV,R_MTR,C_DRV,C_MTR,BLADE power
```

---

## Part 1: Main Cloth Cutting Controller

**File:** [`cloth_cutting_machine/cloth_cutting_machine.ino`](cloth_cutting_machine/cloth_cutting_machine.ino)

### Hardware & Pinout

| Subsystem | Arduino Uno R3 Pin | Configuration / Notes |
|---|---|---|
| Stepper `STEP` | `D3` | `AccelStepper::DRIVER` output |
| Stepper `DIR` | `D4` | Signed step movement (`-moveSteps` forward) |
| Stepper `ENABLE` | `D5` | Active-LOW (`setPinsInverted(false, false, true)`) |
| Blade IR Sensor `OUT` | `D10` | `INPUT_PULLUP` with `10 ms` non-blocking debounce |
| Keypad Rows (`R0`–`R3`) | `D8, D7, D6, D9` | `789` / `456` / `123` / `*0#` |
| Keypad Columns (`C0`–`C2`) | `A0, A1, A2` | Analog pins used as digital inputs |
| I2C LCD `SDA` / `SCL` | `A4` / `A5` | 16×2 character LCD at I2C address `0x27` |

**Required Arduino Libraries:** `Wire.h`, `LiquidCrystal_I2C.h`, `Keypad.h`, `AccelStepper.h`

---

### Cutting Controller State Machine Flowchart

The controller uses an explicit non-blocking `MachineState` state machine so the keypad (`0` Pause/Resume, `*` Cancel) remains responsive in every operating phase, including while the blade IR sensor is `LOW`.

```mermaid
flowchart TD
    BOOT(["Power ON -> Splash Screen 2s"]) --> LEN

    LEN["STATE_ENTER_LENGTH - Input Bag Length mm"]
    SHEETS["STATE_ENTER_SHEETS - Input Sheet Count"]
    FEED_MAN["STATE_MANUAL_FEED - 2=FWD / 8=BACK Jog"]
    READY["STATE_READY - Press # to Start"]

    WAIT_START["STATE_WAIT_START_BLADE_UP - Wait IR HIGH"]
    FEED["STATE_FEEDING - AccelStepper Run - IR Ignored"]
    WAIT_DOWN["STATE_WAIT_BLADE_DOWN - Wait IR LOW"]
    WAIT_UP["STATE_WAIT_BLADE_UP - Wait IR HIGH"]
    DELAY["STATE_POST_BLADE_DELAY - Wait 500 ms"]
    PAUSED["STATE_PAUSED - Motor Stopped - 2/8 Jog Allowed"]
    DONE(["JOB DONE - Display 2s -> Reset"])

    LEN -->|"Press # with valid steps > 0"| SHEETS
    SHEETS -->|"Hold * when empty"| LEN
    SHEETS -->|"Press # with count > 0"| FEED_MAN
    FEED_MAN -->|"Hold *"| SHEETS
    FEED_MAN -->|"Press #"| READY
    READY -->|"Hold *"| LEN

    READY -->|"Press # and IR is HIGH"| FEED
    READY -->|"Press # and IR is LOW"| WAIT_START

    WAIT_START -->|"IR is HIGH"| DELAY

    FEED -->|"Press 0 mid-sheet"| FEED
    FEED -->|"distanceToGo == 0 and pauseRequested"| PAUSED
    FEED -->|"distanceToGo == 0"| WAIT_DOWN

    WAIT_DOWN -->|"IR debounced LOW -> remainingCount--"| WAIT_UP
    WAIT_DOWN -->|"Press 0"| PAUSED

    WAIT_UP -->|"IR HIGH and remainingCount > 0"| DELAY
    WAIT_UP -->|"IR HIGH and remainingCount == 0"| DONE
    WAIT_UP -->|"Press 0 even if IR is LOW"| PAUSED

    DELAY -->|"IR drops LOW"| WAIT_UP
    DELAY -->|"500 ms elapsed"| FEED
    DELAY -->|"Press 0"| PAUSED

    PAUSED -->|"Press 0 (from Feed / Wait Down)"| WAIT_DOWN
    PAUSED -->|"Press 0 (from Blade Up)"| WAIT_UP
    PAUSED -->|"Press 0 (from Delay)"| DELAY
    PAUSED -->|"Hold * -> Cancel Job"| LEN
    DONE --> LEN

    classDef setup fill:#1e3a8a,stroke:#60a5fa,color:#ffffff,stroke-width:2px
    classDef wait fill:#92400e,stroke:#fbbf24,color:#ffffff,stroke-width:2px
    classDef active fill:#065f46,stroke:#34d399,color:#ffffff,stroke-width:2px
    classDef pause fill:#7c2d12,stroke:#fb923c,color:#ffffff,stroke-width:2px
    classDef done fill:#4c1d95,stroke:#a78bfa,color:#ffffff,stroke-width:2px

    class BOOT,LEN,SHEETS,FEED_MAN,READY setup
    class WAIT_START,WAIT_DOWN,WAIT_UP,DELAY wait
    class FEED active
    class PAUSED pause
    class DONE done
```

> [!IMPORTANT]
> **Full-Sheet Feed Guarantee:** During `STATE_FEEDING`, `IR_SENSOR_PIN` (`D10`) is deliberately **ignored** until `stepper.distanceToGo() == 0`. Optical chatter or noise spikes while moving cannot cut a sheet short.

> [!TIP]
> **Post-Blade Clearance Delay:** After the blade finishes cutting (`LOW`) and returns UP (`HIGH`), `STATE_POST_BLADE_DELAY` waits **`500 ms`** before starting the next feed cycle (`blade down -> blade up -> 0.5 s delay -> feed`).

---

### Sequence of Operations (Normal Cut & Mid-Feed Pause)

```mermaid
sequenceDiagram
    autonumber
    participant Op as Operator
    participant Uno as Arduino Uno R3
    participant Step as NEMA 34 Stepper
    participant IR as Blade & IR (D10)
    participant LCD as 16x2 I2C LCD

    rect rgba(59, 130, 246, 0.16)
        Note over Op,LCD: Phase 1 - Job Setup & Cloth Positioning
        Op->>Uno: Enter Length (e.g. 19.5 mm) + #
        Uno->>LCD: Show NO OF SHEETS
        Op->>Uno: Enter Sheet Count + #
        Uno->>LCD: Show 2=FORWARD 8=BACK
        Op->>Uno: Hold 2 or 8 to position cloth
        Uno->>Step: runSpeed(-200 or +200)
        Op->>Uno: Press # to confirm -> # to START
    end

    rect rgba(16, 185, 129, 0.16)
        Note over Op,LCD: Phase 2 - Full Sheet Feed & Blade Sync (Sheet N)
        Uno->>LCD: SHEET 1/N
        Uno->>Step: moveTo(-moveSteps) at 700 steps/s
        Note right of Step: IR sensor ignored while distanceToGo != 0
        Step-->>Uno: distanceToGo() == 0 (Full length fed)
        Uno->>LCD: WAITING BLADE...
        IR-->>Uno: Blade Drops -> D10 LOW (10 ms debounced)
        Uno->>Uno: remainingCount--
        Uno->>LCD: WAIT BLADE UP...
        IR-->>Uno: Blade Rises -> D10 HIGH (10 ms debounced)
        Uno->>LCD: STARTING NEXT...
        Uno->>Uno: Non-blocking 500 ms delay
    end

    rect rgba(245, 158, 11, 0.18)
        Note over Op,LCD: Phase 3 - Mid-Feed Pause Catch (Press 0 During Feed)
        Uno->>Step: Feeding Sheet 2 (e.g. 14 of 20 inches)
        Op->>Uno: Press 0 (Pause)
        Uno->>LCD: Row 1 -> PAUSE PENDING...
        Note over Uno,Step: Motor continues until 100% of Sheet 2 is fed
        Step-->>Uno: distanceToGo() == 0
        Uno->>LCD: PAUSED 2=FW 8=BK / 0=RESUME *H=QUIT
        Op->>Uno: Press 0 (Resume) -> or Hold * (Quit)
        Uno->>Uno: Resume WAIT_BLADE_DOWN
    end
```

---

### Keypad Controls & Calibration

| Key | `ENTER LENGTH` | `ENTER SHEETS` | `MANUAL FEED` | `READY` | Active Run (`FEEDING` / `WAIT`) | `PAUSED` |
|---|---|---|---|---|---|---|
| **`0`–`9`** | Append digit (max `10` chars) | Append digit (max `7` chars) | Ignored (`2`/`8` jog) | Ignored | **`0`** = Pause (after sheet completes if feeding; immediately if waiting) | **`0`** = Resume (`2`/`8` jog) |
| **Tap `*`** | Insert `.` (or `0.` if empty) | Ignored | Ignored | Ignored | Ignored | Ignored |
| **Hold `*`** | Delete last char | Delete last char; back to Length if empty | Back to Sheets | Cancel & Reset | Ignored | Cancel & Reset |
| **Hold `2` / `8`** | — | — | Jog Forward (`-200`) / Back (`+200`) | — | — | Jog Forward (`-200`) / Back (`+200`) |
| **`#`** | Validate `steps > 0` & Next | Validate `count > 0` & Next | Confirm & Ready | Start Job | Ignored | Ignored |

**Motion & Calibration Constants (`cloth_cutting_machine.ino`):**
- `stepsPerTurn = 400` microsteps/rev
- `MM_PER_TURN = 11.75` mm/rev
- `MAX_SPEED = 700.0` steps/s *(Spec reference: `1100.0` — adjust if motor tuning permits)*
- `ACCEL = 6000.0` steps/s² *(Spec reference: `9000.0` — adjust if motor tuning permits)*
- `Turns = Length (mm) / 11.75`
- `Steps = (long)((Length / 11.75) * 400 + 0.5)`

---

## Part 2: Cloth Roll Feeder Supplement

**File:** [`cloth_roll_feeder/cloth_roll_feeder.ino`](cloth_roll_feeder/cloth_roll_feeder.ino)

Unwinds the bulk non-woven cloth roll smoothly using PWM ramping and monitors slack with an IR sensor so the main cutting machine never pulls against roll inertia.

### Hardware & Pinout (Roll Feeder)

| Component | Arduino Pin | Configuration / Constants |
|---|---|---|
| IR Loop / Object Sensor | `D2` | `INPUT` (`LOW` = object present, `HIGH` = no object) |
| Relay Toggle Buttons 1, 2, 3 | `D3, D4, A2` | `INPUT_PULLUP`, `50 ms` debounce |
| Relay Outputs 2, 3, 4 | `D7, D8, D6` | Active-LOW (`HIGH` = OFF at startup) |
| Warning Buzzer | `D5` | `1500 Hz` tone (`SLOW`: `400/1200 ms`, `FAST`: `150/150 ms`) |
| BTS7960 `RPWM` / `LPWM` | `D9` / `D10` | `R_EN` & `L_EN` tied to `5 V` logic |
| Manual Forward / Backward | `D11` / `D12` | `INPUT_PULLUP` (`LOW` = pressed) |

**Speed Settings:** `S1_PWM = 220` (fast unwind) `>` `S3_PWM = 180` (manual jog) `>` `S2_PWM = 150` (slow unwind).

---

### Roll Feeder Control Flowchart

```mermaid
flowchart TD
    R_START(["Startup - PWM=0 - Relays OFF"]) --> R_IDLE

    R_IDLE{"operationStarted?"}
    R_IDLE -->|"No - Both D11+D12 Held"| R_AUTO_ON["Set operationStarted = true"]
    R_IDLE -->|"No - One Button and IR HIGH"| R_ST_JOG["Jog Dir +/- at S3_PWM 180"]
    R_IDLE -->|"No - IR LOW or No Button"| R_STOP0["Target PWM = 0 - Buzzer OFF"]

    R_AUTO_ON --> R_IR
    R_IDLE -->|"Yes"| R_IR{"IR_SENSOR D2 State?"}

    R_IR -->|"LOW = Object Detected"| OBJ_T{"objectDuration < 500 ms?"}
    OBJ_T -->|"Yes"| OBJ_S2["Forward at S2_PWM 150 - Buzzer OFF"]
    OBJ_T -->|"No >= 500 ms"| OBJ_STOP["Ramp to PWM 0 - Slow Beep Mode 1"]

    R_IR -->|"HIGH = No Object"| NO_T{"elapsed vs 10000 ms"}
    NO_T -->|"< 10000 ms"| NO_S1["Forward at S1_PWM 220 - Buzzer OFF"]
    NO_T -->|">= 10000 ms"| MAN_WIN{"Single Manual Button Held?"}

    MAN_WIN -->|"Yes -> Override Active"| MAN_JOG["Manual Jog +/- at S3_PWM 180 - Siren Mode 2"]
    MAN_WIN -->|"No or Both Held"| NO_STOP["Ramp to PWM 0 - Fast Siren Mode 2"]

    classDef init fill:#312e81,stroke:#818cf8,color:#ffffff,stroke-width:2px
    classDef dec fill:#1e3a8a,stroke:#60a5fa,color:#ffffff,stroke-width:2px
    classDef run fill:#065f46,stroke:#34d399,color:#ffffff,stroke-width:2px
    classDef warn fill:#92400e,stroke:#fbbf24,color:#ffffff,stroke-width:2px
    classDef stop fill:#7f1d1d,stroke:#f87171,color:#ffffff,stroke-width:2px

    class R_START,R_AUTO_ON init
    class R_IDLE,R_IR,OBJ_T,NO_T,MAN_WIN dec
    class R_ST_JOG,OBJ_S2,NO_S1,MAN_JOG run
    class OBJ_STOP warn
    class R_STOP0,NO_STOP stop
```

> [!NOTE]
> In the committed `cloth_roll_feeder.ino`, both `SLOW_WARNING_TIME` and `STOP_WARNING_TIME` are set to `10000` (`10 s`), so the `else if (elapsed < STOP_WARNING_TIME)` branch (`S2_PWM` + slow beep) is currently skipped and transitions directly from `S1_PWM` (`< 10 s`) to `0` PWM + fast siren (`>= 10 s`). Adjust `SLOW_WARNING_TIME` (e.g., `5000`) if you want a two-step warning ramp.

---

### Motor Ramp & Relay Sequence

```mermaid
sequenceDiagram
    participant Op as Operator / Sensors
    participant MCU as Arduino Uno / Nano
    participant HBr as BTS7960 (RPWM/LPWM)
    participant Rel as Relays 2-4 & Buzzer

    rect rgba(124, 58, 237, 0.16)
        Note over Op,HBr: Smooth Acceleration & Safe Direction Reversal
        Op->>MCU: Direction reversal requested (+1 to -1)
        MCU->>HBr: Ramp currentPWM down by 2 every 10 ms to 0
        MCU->>MCU: Hold PWM = 0 for REVERSAL_PAUSE (250 ms)
        MCU->>HBr: Switch active pin (RPWM <-> LPWM) & ramp up to S3_PWM
    end

    rect rgba(16, 185, 129, 0.16)
        Note over Op,Rel: Independent Debounced Relay Toggles (Active-LOW)
        Op->>MCU: Press BUTTON1 (D3) / BUTTON2 (D4) / BUTTON3 (A2)
        MCU->>MCU: 50 ms debounce check
        MCU->>Rel: Toggle RELAY2 (D7) / RELAY3 (D8) / RELAY4 (D6)
    end
```

---

## Electrical Safety & EMI Protection Guide

> [!CAUTION]
> **Separate 220 V AC Contactor Wiring from the Logic Enclosure:**
> Never route 220 V AC blade-motor pushbutton or contactor coil wires inside the same enclosure as the Arduino, keypad, or I2C LCD. Breaking an inductive contactor coil generates high-voltage RF arcs that couple through the air into `SDA`/`SCL` (`A4`/`A5`), `RESET`, and `D10`—causing **MCU resets**, **garbled LCD characters**, and **false step/sensor triggers**.

> [!WARNING]
> **Enclosure Grounding & Surge Suppression:**
> - Scrape paint to bare metal at a grounding bolt on any iron control box and bond it solidly to **Mains Earth (`PE`)** while keeping the Arduino mounted on an insulating plastic plate.
> - Install an **RC snubber / 275 V AC varistor** directly across the blade contactor coil (`A1`–`A2`).

> [!TIP]
> **Signal & Power Integrity Best Practices:**
> - Power the Arduino from a dedicated, isolated DC adapter rather than tapping the 48 V stepper rail.
> - Place `100 µF` electrolytic + `0.1 µF` ceramic decoupling capacitors across `5 V–GND` at both the Arduino and LCD, and a `0.1 µF` ceramic filter capacitor from `D10` (`IR_SENSOR_PIN`) to `GND`.
> - Keep I2C (`A4`/`A5`) and `STEP`/`DIR` wires short, twisted with `GND`, and physically separated from 48 V stepper phase cables.
