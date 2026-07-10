# Power Outage Monitor — Build Guide

A battery-independent monitor that logs every utility outage at your address and
emails you a summary when power returns. It uses your **APC BR1500G** as its
backup and a second charger as a dead-simple mains sensor — no line-voltage
wiring anywhere, and nothing plugged into the UPS data port.

See `outage_monitor_schematic.svg` for the wiring picture. Firmware is
`outage_monitor.ino`; the monthly report tool is `outage_report.py`.

---

## The idea in one paragraph

Two cheap USB chargers do all the work. **Charger A** lives on a UPS
**Battery-Backup** outlet and powers the ESP32, so the board keeps running right
through an outage. **Charger B** lives on a **Surge-Only** outlet (or any wall
socket) — that outlet gets *no* battery power, so the instant utility power
drops, Charger B dies. The ESP32 watches Charger B's 5 V through a divider on one
GPIO: 5 V present = power OK, 5 V gone = outage. The board timestamps both edges
off its own NTP-synced clock, logs them to flash, and emails you once Wi-Fi is
back.

---

## Bill of materials

- ESP32-C3 Super Mini (you have it)
- 2× 5 V USB wall chargers (any amperage — one powers, one senses)
- 1× 10 kΩ resistor (R1), 1× 15 kΩ resistor (R2), ¼ W, any tolerance
- 1× 100 nF ceramic capacitor (C1) — optional noise filter
- 1× USB cable to sacrifice for Charger B (to reach its 5 V/GND wires), or a USB
  breakout board
- Perfboard or mini breadboard, hookup wire, solder
- APC Back-UPS Pro 1500 (BR1500G) — you have it
- **Optional:** 1S LiPo (2000 mAh+) + a **load-sharing** TP4056 board, only if you
  want to outlast the UPS on very long outages

---

## Step-by-step assembly

**1. Prep Charger B as the sensor.**
Cut the USB cable that goes with Charger B and strip the **red (+5 V)** and
**black (GND)** wires. (Ignore green/white data wires.) A cheap USB breakout
board does the same job with no cutting.

**2. Build the divider.**
On perfboard or a breadboard, wire it exactly as in the schematic:

| From | To |
|---|---|
| Charger B **+5 V** | R1 (10 kΩ) → **SENSE node** |
| SENSE node | R2 (15 kΩ) → **GND** |
| SENSE node | C1 (100 nF) → **GND**  *(optional)* |
| SENSE node | ESP32 **GPIO3** |
| Charger B **GND** | ESP32 **GND**  ← critical, see step 4 |

With Charger B powered, the SENSE node sits at **5 × 15 / (10 + 15) = 3.0 V** — a
solid logic HIGH, safely under 3.3 V. When Charger B dies, R2 pulls the node to
**0 V**.

**3. Power the ESP32.**
Plug **Charger A** into the ESP32's USB port (or feed its 5 V/GND to the board's
**5V** and **GND** pins — never the 3V3 pin).

**4. Tie the grounds together (do not skip).**
Charger A and Charger B are separate power supplies. The divider's 3.0 V is only
meaningful if Charger B shares a ground reference with the ESP32. Run a wire from
**Charger B GND → ESP32 GND**. In the schematic this is the **common ground
rail** where every ground meets.

**5. Place the chargers on the right outlets.**
- **Charger A → a Battery-Backup outlet** on the UPS (keeps the ESP32 alive).
- **Charger B → a Surge-Only outlet** on the UPS, or a plain wall socket (this is
  what goes dark during an outage).
Getting these two swapped is the one mistake that breaks the whole thing: if
Charger B is on a backup outlet it never sees the outage, and if the ESP32 is on
a surge-only outlet it dies with the power.

**6. (Optional) Add the LiPo.**
If you want to survive outages longer than the UPS runtime, put a load-sharing
TP4056 between Charger A and the ESP32: Charger A → TP4056 **IN**, LiPo → TP4056
**BAT**, TP4056 **OUT** → ESP32 **5V/VIN**. The board then keeps logging even if
the UPS shuts down, so you still catch the exact restore time.

---

## Firmware setup

1. In Arduino IDE, install the **ESP Mail Client** library (by Mobizt) via Library
   Manager.
2. Open `outage_monitor.ino` and fill in the five fields at the top:
   `WIFI_SSID`, `WIFI_PASS`, `SENDER_EMAIL`, `SENDER_APP_PASSWORD`,
   `RECIPIENT_EMAIL`.
3. **Gmail App Password:** turn on 2-Step Verification on the sending account,
   then Google Account → Security → App passwords → generate one, and paste the
   16-character string into `SENDER_APP_PASSWORD` (not your normal password).
4. The C3 Super Mini pin map is already the active block, so `SENSE_PIN` is
   GPIO3 and no code changes are needed.

### Flashing the C3 Super Mini
- Board: **ESP32C3 Dev Module**. Enable **USB CDC On Boot: Enabled** so the
  serial monitor works over USB.
- If upload fails to connect, hold **BOOT (GPIO9)**, tap **RST**, release BOOT to
  force the bootloader, then upload again.

---

## Bring-up and testing

1. Open Serial Monitor at 115200. On boot you should see
   `Boot complete. Mains present.` and the LED slow-blinking.
2. **Simulate an outage:** unplug **Charger B**. After the 3 s debounce the
   serial prints `*** POWER OUT ***` and the LED goes solid.
3. **Restore:** plug Charger B back in. Serial prints the restore line, the event
   is appended to the flash log, and (once Wi-Fi is up) the summary email lands.
4. Browse to the board's IP address to see status; add `/log` to download the raw
   `outages.csv`.

---

## Monthly report

1. Go to `http://<device-ip>/log` and save `outages.csv`.
2. Run the report generator:
   ```
   python outage_report.py outages.csv --month 2026-07 \
     --name "Your Name" --address "Your address" \
     --account "Account #" --utility "Rocky Mountain Power" \
     --out july_2026_outage_report.pdf
   ```
3. That PDF is a factual, timestamped interruption log — suitable for a bill-credit
   request or a PUC reliability complaint.

---

## Troubleshooting

- **No email:** check the App Password (not the account password), SMTP port 465,
  and that the board got an NTP time sync (TLS fails with a bad clock).
- **False outage triggers / flicker:** raise `DEBOUNCE_MS`, and add C1 if you
  skipped it.
- **SENSE stuck HIGH or LOW:** re-check the divider values and confirm the
  **common ground** wire between Charger B and the ESP32.
- **Won't flash:** use the BOOT+RST bootloader trick above.

---

## Safety

Nothing you build touches line voltage. The only things on mains are two sealed,
commercial USB chargers and the UPS itself. Keep the low-voltage wiring tidy so
nothing shorts against the ESP32.
