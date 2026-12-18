# Automated Cloth Cutting Machine

Arduino firmware for an automated non-woven bag/cloth feeding and cutting system, consisting of two independent controller sketches:

1. **`cloth_cutting_machine/cloth_cutting_machine.ino`** — Main length-indexing stepper controller with 16×2 I2C LCD UI, 4×3 keypad input, manual jog, and blade IR sensor synchronization.
2. **`cloth_roll_feeder/cloth_roll_feeder.ino`** — Supplement cloth roll unwinding/feeding controller using a BTS7960 H-bridge DC motor driver, IR slack/object sensor, relay toggle controls, and warning buzzer.

---

## Repository Structure

```text
.
├── cloth_cutting_machine/
│   └── cloth_cutting_machine.ino   # Main NEMA 34 stepper length-feed & blade-sync controller
├── cloth_roll_feeder/
│   └── cloth_roll_feeder.ino       # Supplement BTS7960 roll-feeder controller
└── README.md
```

---

## 1. Cloth Cutting Machine (`cloth_cutting_machine/cloth_cutting_machine.ino`)

Controls a NEMA 34 stepper motor to feed exact cloth lengths for bag manufacturing and synchronizes feeding with an external cutting blade monitored by an IR sensor.

### Hardware
- **Controller:** Arduino Uno R3
- **Actuator:** NEMA 34 stepper motor + external stepper driver (`STEP/DIR/EN`, active-LOW enable)
- **Power Supply:** 48 V, 7.2 A stepper supply (separate regulated supply recommended for Arduino)
- **Display:** 16×2 I2C LCD (I2C address `0x27`)
- **Input:** 4×3 Matrix Keypad
- **Sensor:** IR blade-position sensor (`HIGH` = blade UP, `LOW` = blade DOWN)

### Pin Configuration

| Component | Arduino Pin | Notes |
|---|---|---|
| Stepper `STEP` | `D3` | `AccelStepper::DRIVER` |
| Stepper `DIR` | `D4` | Signed step direction |
| Stepper `ENABLE` | `D5` | Inverted (`LOW` = enabled) |
| IR Sensor `OUT` | `D10` | `INPUT_PULLUP`, 10 ms debounce |
| Keypad Rows (R0–R3) | `D8, D7, D6, D9` | Row-major layout (`789 / 456 / 123 / *0#`) |
| Keypad Columns (C0–C2) | `A0, A1, A2` | — |
| LCD `SDA` / `SCL` | `A4` / `A5` | I2C `0x27`, 16×2 |

### Required Arduino Libraries
- `Wire` (built-in)
- `LiquidCrystal_I2C`
- `Keypad`
- `AccelStepper`

### Calibration & Motion Settings

| Parameter | Value in Sketch | Description |
|---|---|---|
| `stepsPerTurn` | `400` | Microsteps per motor revolution |
| `MM_PER_TURN` | `11.75` | Calibrated cloth travel per revolution (mm) |
| `MAX_SPEED` | `700.0` steps/s | Max automatic feed speed (spec reference: `1100`) |
| `ACCEL` | `6000.0` steps/s² | Stepper acceleration (spec reference: `9000`) |
| `MANUAL_FEED_SPEED` | `200.0` steps/s | Constant jog speed for manual feed (`2` / `8`) |
| `IR_DEBOUNCE_MS` | `10` ms | Non-blocking IR sensor filter |
| `BLADE_UP_DELAY_MS` | `500` ms | Safety delay after blade returns UP before feeding |

Formula:
- `Turns = Length (mm) / 11.75`
- `Steps = round(Turns * 400)`

### Keypad Controls

| Key | Function |
|---|---|
| `0`–`9` | Enter bag length (mm) or sheet count |
| Tap `*` | Insert decimal point `.` (length entry screen) |
| Hold `*` | Backspace 1 character; go back to previous setup screen when empty / in manual feed; cancel job on `READY` or `PAUSED` |
| Hold `2` / `8` | Manual forward (`2`) / backward (`8`) jog during `MANUAL FEED` or `PAUSED` |
| `#` | Confirm current input / step forward (`LENGTH` → `SHEETS` → `MANUAL FEED` → `READY` → `START`) |
| `0` (while running) | Pause / Resume job |

### Operating Cycle & Pause Behavior
1. Enter bag length (mm) and number of sheets, optionally jog cloth into position (`2`/`8`), and press `#` on `READY` to start.
2. **Full-sheet feed guarantee:** Once a sheet begins feeding (`STATE_FEEDING`), the IR sensor is ignored until all `moveSteps` finish so noise or mid-feed triggers cannot cause short cuts.
3. **Blade synchronization:** After feeding completes (`distanceToGo() == 0`), the controller waits for:
   `blade down (LOW)` → decrement sheet count → `blade up (HIGH)` → `0.5 s delay` → start next sheet (or `JOB DONE!` on the final sheet).
4. **Pause anytime (`0`):**
   - Pressing `0` while waiting for the blade (`LOW` or `HIGH`) or during the 0.5 s delay pauses immediately.
   - Pressing `0` while a sheet is actively feeding displays `PAUSE PENDING...`, finishes feeding 100% of the current sheet, and then enters `PAUSED` (where `2`/`8` manual jog and `*` hold cancel are available).

---

## 2. Cloth Roll Feeder (`cloth_roll_feeder/cloth_roll_feeder.ino`)

Controls a DC motor via a **BTS7960 H-bridge** to unwind non-woven cloth rolls smoothly into the cutting machine, with IR loop/object detection, manual jog/override, relay outputs, and a warning buzzer.

### Pin Configuration

| Component | Arduino Pin | Notes |
|---|---|---|
| IR Sensor | `D2` | `INPUT` (`LOW` = object detected, `HIGH` = no object) |
| Relay Toggle Buttons 1–3 | `D3, D4, A2` | `INPUT_PULLUP` (50 ms debounce) |
| Relay Outputs 2–4 | `D7, D8, D6` | Active-LOW (`HIGH` = OFF) |
| Warning Buzzer | `D5` | `1500` Hz tone (`SLOW` / `FAST` patterns) |
| BTS7960 `RPWM` / `LPWM` | `D9` / `D10` | `R_EN` & `L_EN` tied to 5 V |
| Manual Forward / Backward | `D11` / `D12` | `INPUT_PULLUP` |

### Behavior Summary
- **Startup mode:** Hold `FORWARD` (`D11`) or `BACKWARD` (`D12`) to jog at `S3_PWM` (`180`) while `IR == HIGH`. Hold **both** buttons simultaneously to enter automatic mode.
- **Automatic mode:**
  - Smooth PWM ramping (`RAMP_STEP = 2` every `10 ms`, `250 ms` pause before direction reversal).
  - When `IR == LOW` (cloth slack/object present): runs at `S2_PWM` (`150`) for `OBJECT_STOP_TIME` (`500 ms`), then ramps to `0` with slow warning beep (`warningMode = 1`).
  - When `IR == HIGH` (no object): runs at `S1_PWM` (`220`) until `SLOW_WARNING_TIME` (`10000 ms`), then stops with fast warning beep (`warningMode = 2`) and opens manual override (`S3_PWM`). *(Note: `SLOW_WARNING_TIME` and `STOP_WARNING_TIME` are both currently `10000` in code, so the intermediate `S2_PWM` stage between them is skipped.)*

---

## Hardware & EMI Notes

Because this machine switches both a **48 V / 7.2 A NEMA 34 stepper driver** and a **220 V AC blade motor contactor**:
- Keep **220 V AC** contactor pushbutton wiring **outside** the Arduino enclosure (or switch the contactor via a low-voltage DC relay outside the box) to prevent inductive switching spikes from resetting the Uno or scrambling I2C LCD characters.
- Install an **RC snubber / varistor** across the contactor coil (`A1–A2`).
- Earth-ground (`PE`) any metal enclosure directly to bare metal while keeping the Arduino mounted on an insulating plate.
- Keep `A4`/`A5` (I2C) and `D10` (IR) leads short and separated from high-current motor/AC cables, with `100 µF + 0.1 µF` decoupling across `5 V–GND` and `0.1 µF` across `D10–GND`.
