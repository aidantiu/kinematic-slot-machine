# Kinematic Arduino Slot Machine

CMPE 403, Activity 12. A tabletop slot machine on an Arduino Uno R3 with a pull lever. The lever is a potentiometer: the firmware measures how fast you pull it, and that speed sets how fast the reels start spinning.

## Wiring

| Uno pin | Connects to |
|---|---|
| A0 | Lever potentiometer middle pin (wiper); outer pins to 5V and GND |
| A1 | Nothing (left floating; used as a noise source for random numbers) |
| A4 (SDA), A5 (SCL) | LCD I2C backpack and AT24C256 module, both on the same two wires |
| D2, D3, D4, D5 | Keypad rows 1 to 4 |
| D6, D7, D8, D9 | Keypad columns 1 to 4 |
| D10 | Passive buzzer + (buzzer − to GND) |
| D11 | 220 Ω resistor → green LED → GND |
| D12 | 220 Ω resistor → red LED → GND |
| D0, D1 | Leave free (USB Serial logging) |
| 5V, GND | Breadboard power rails for the LCD, AT24C256, pot and LEDs |

- LCD address 0x27 or 0x3F: the firmware detects either one.
- AT24C256: address jumpers A0–A2 all low (address 0x50).
- If keypad keys come out wrong, the ribbon order differs: fix `ROW_PINS` / `COL_PINS` using `tests/hw/03_keypad`.

## Controls

| Key | Action |
|---|---|
| 0–9 | Enter digits |
| `#` | Enter / yes |
| `*` | Delete a digit; on the playing screen, sound on/off; at a confirmation, no |
| A / B / C | Bet 10 / 50 / 100 |
| D | Quit (asks twice) |
| Hold `#` 1.5 s on the playing screen | 100-spin diagnostic, CSV printed to Serial |

### How a game goes
1. Type a 4-digit user ID and press `#`. A new ID creates an account with 1000 credits and password `0000`.
2. Type the password. With the default `0000` you must set a new one before playing. Three wrong passwords lock login for 15 s.
3. Pick a bet (A/B/C), then pull the lever. A slow or partial pull shows `PULL HARDER!`.
4. The reels spin and lock left to right. The result screen shows the win or loss and your new credit total.
5. `#` plays again, D quits.

### Payouts

| Three of a kind | Pays | Chance per reel |
|---|---|---|
| Seven | 150× bet | 1/15 |
| Diamond | 50× | 2/15 |
| Bell | 25× | 3/15 |
| Cherry | 10× | 4/15 |
| Bar | 6× | 5/15 |

A left pair (reel 1 = reel 2, reel 3 different) returns half the bet; other pairs pay nothing. Theoretical return to player: (2615 + 0.5 × 600) / 3375 = 86.37%; hit frequency 24.4%.

## Run it in Wokwi (no hardware needed)

The simulation has the Uno, LCD, keypad, buzzer, LEDs and a slide potentiometer as the lever. Wokwi has no AT24C256, so the game runs on the internal EEPROM only (you'll see a warning on Serial; that's expected).

### Option A: wokwi.com in the browser
1. Go to https://wokwi.com and start a new **Arduino Uno** project.
2. Replace `sketch.ino` with the contents of `SlotMachine/SlotMachine.ino`.
3. Add files named `game.h` and `types.h` (the file tab menu → *New file*) and paste their contents from `SlotMachine/`.
4. Replace `diagram.json` with `SlotMachine/diagram.json`.
5. Open the *Library Manager* tab and add **Keypad** and **LiquidCrystal I2C**.
6. Press the green play button.

### Option B: VS Code
1. Install the **Wokwi Simulator** extension and run *Wokwi: Request a New License* once.
2. Compile:
   ```sh
   arduino-cli lib install "Keypad" "LiquidCrystal I2C"
   arduino-cli compile -b arduino:avr:uno --output-dir SlotMachine/build SlotMachine
   ```
3. Open `SlotMachine/diagram.json` and run *Wokwi: Start Simulator*.

### Using the simulation
- Click the keypad keys on screen.
- **Pulling the lever:** drag the slide potentiometer from left to right quickly, then back to the left. Faster drags give longer spins. A slow drag shows `PULL HARDER!`.
- Open the Serial Monitor to see the CSV logs and type the commands below.

## Flash the real Uno

1. Install the libraries: Arduino IDE → Library Manager → **Keypad** (Mark Stanley, Alexander Brevig) and **LiquidCrystal I2C** (Frank de Brabander).
2. Open `SlotMachine/SlotMachine.ino`, select *Arduino Uno* and the port, then Upload.
3. Open the Serial Monitor at **115200** baud, newline line ending.

Or with the CLI:
```sh
arduino-cli compile -b arduino:avr:uno SlotMachine
arduino-cli upload -b arduino:avr:uno -p /dev/cu.usbmodemXXXX SlotMachine
```

## Build and test order

Add one part at a time; each step has a test sketch in `tests/hw/`.

| Step | Sketch | Pass when |
|---|---|---|
| 1. Power rails | — | LED probe lights on every rail |
| 2. LEDs, buzzer | `01_leds_buzzer` | Green, red, then a beep, repeating |
| 3. I2C | `02_i2c_scan` | LCD at 0x27/0x3F, AT24C256 at 0x50, read-back OK |
| 4. Keypad | `03_keypad` | Every key prints its own label; "All 16 keys seen" |
| 5. Lever | `04_lever` | Reading rises when pulled; note the full-pull delta and speeds |
| 6. Full game | `SlotMachine` | Login → password change → bet → spin → result → again → quit |
| 7. Memory | `SlotMachine` + `stress` | Accounts survive USB pulls and moving the AT24C256 to another Uno |

### Lever tuning
Settings live at the top of `SlotMachine.ino`:

| Setting | Meaning | How to set it |
|---|---|---|
| `LEVER_INVERT` | Reading falls when pulled | `true` if step 5 shows it falling |
| `LEVER_END_DELTA` | How far counts as a full pull (sensitivity) | About 80% of the largest delta a full pull reaches |
| `SPEED_MIN` / `SPEED_MAX` | Pull speeds (counts/s) for the slowest accepted / fastest spin | From the slow and fast speeds step 5 prints |
| `FRICTION` | How quickly the reels slow down | Higher = shorter spins |

Keeps saying `PULL HARDER!`? Lower `LEVER_END_DELTA` or `SPEED_MIN`, or give the lever more travel on the pot.

## Serial commands and data logs

115200 baud, newline line ending.

| Command | Output |
|---|---|
| `help` | List of commands |
| `diag [n]` | n random spins (default 100): one row per spin, symbol counts and RTP vs theory |
| `bench [n]` | Write time of the internal EEPROM vs the AT24C256 |
| `stress` | Saves account 9999 over and over; pull the USB, reconnect, and read the `BOOT` lines |
| `lever` | Live lever readings on/off |
| `dump` | Both stored copies of every account |
| `resetpw <id>` | Reset that player's password to 0000 |
| `wipe YES` | Erase every account |

Lines printed automatically:

| Prefix | When | Fields |
|---|---|---|
| `SPIN` | Every spin | id, bet, pull speed, pull ms, reel start speed, spin ms, three symbols, payout, credits |
| `SAVE` | Every save | slot, id, counter, internal µs, external µs |
| `BOOT` | Power-on | slot, id, internal valid, external valid, both counters, repair action |

Copy these from the Serial Monitor into a spreadsheet for Section 12.8.1.

## How saving works

Each account (ID, password, credits) is a 16-byte record with an XOR checksum and a save counter, stored in both the Uno's EEPROM and the AT24C256. The internal copy is written first, then the external one, so a power cut can damage at most one copy. On boot the newer valid copy repairs the other. Credits are saved when the lever is pulled, before the reels animate.

## Tests on a PC (no hardware)

**Full firmware simulation** runs the real `SlotMachine.ino` against simulated parts: LCD, keypad, lever, internal EEPROM, AT24C256 with its 5 ms write cycle, power cuts, and swapping the chip to a blank Uno.

```sh
c++ -std=c++17 -O1 -w -I tests/sim/mock -I SlotMachine tests/sim/sim_test.cpp -o /tmp/sim_test && /tmp/sim_test
```

It scripts every flow: new player and forced password change, lockout, bets, weak pulls, 60 spins with a credit check on each, quit, diagnostic, mute, a power cut at every byte of a save, portability, a missing AT24C256, LCD at 0x3F, and the admin commands.

**Game logic tests** check the exact RTP, that reels always stop on the drawn symbol, the save-record checksum against interrupted writes, and the random number spread:

```sh
c++ -std=c++17 -I SlotMachine tests/native/test_game.cpp -o /tmp/test_game && /tmp/test_game
```
