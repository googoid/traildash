# Air bag pressure (`air/`)

Part of [TrailDash](../README.md).

The last screen shows the pressure in the left and right air bags: red outside the limits
(`air_low` / `air_high` in `config.txt`, 5 and 35 psi by default), amber within 3 psi of them. There is no
alarm. Both values are in the drive log. A second **XIAO ESP32-C6** reads two sensors
(1/8 NPT, 0–100 psi, 5 V supply, 0.5–4.5 V output) and sends them over Bluetooth LE.

![Wiring: 12 V through a fuse and a 5 V converter; each sensor signal through a 10k/10k divider to D1 (left) and D2 (right), the 5 V supply through another to D0](air-wiring.png)

- **Never connect a sensor output straight to the XIAO**: 4.5 V damages its 3.3 V pins.
- Set the converter to 5.0 V before connecting anything. The diode keeps USB from powering the
  converter and sensors, so on USB alone the screen shows **NO SUPPLY**.
- Wire colors differ between sellers. Find supply, ground and signal with a multimeter first: the
  signal is about 0.5 V with the sensor open to the air. By default TrailDash expects an output that
  follows the supply (20 % more at 6 V than at 5 V; test that without the XIAO connected). If yours stays
  the same, set `air_ratiometric = 0` in `config.txt`.
- Put one tee in each bag's line, between the bag and any valve linking the two sides. Let the air
  out first, and check every joint with soapy water afterwards.

```sh
cd air && pio run -t upload
```

The XIAO only sends voltages. TrailDash works out the pressures and keeps the calibration in `config.txt`,
so it needs an SD card, and the XIAO never has to be reflashed or opened for it.

**Calibrate in the iPhone app**: *TrailDash → Calibration → Calibrate Sensors*, with the ignition on. Tap a side, then:

1. **Zero:** let all the air out of that bag, leave its valve open and tap *Set to Zero*. Refused if the sensor
   reads more than 4 psi above or 6 psi below its nominal zero.
2. **Gauge:** inflate the bag to about 30 psi, measure it with a gauge you trust, type that value (10–100 psi)
   and tap *Match to Gauge*. Refused if the sensor is more than 15 % off.

Close the valve linking the two bags first, or do both sides with it open. Both steps wait for a steady reading.
*Reset* brings back the nominal values. If the page is missing after a firmware update, turn the phone's
Bluetooth off and on.

Status: **NO SENSOR** = no Bluetooth link or no data for 3 s, **CHECK WIRE** = the signal is outside
what the sensor can produce, **NO SUPPLY** = the sensors have less than 4.6 V, **OVER RANGE** = above
100 psi. LED as on the remote IMU; the XIAO's own serial output shows the raw voltages. Protocol: `shared/air_link.h`. Serial `a` on the display
prints link and sensor values.

## Outdoor box (`enclosure/air_box.py`)

![Exploded view: base, TPU gasket, lid, TPU cable bushings, the clamp plate and eight screws](../enclosure/renders/air_box_exploded.png)

Holds the XIAO (wires soldered directly, no pin headers), an MP1584 mini buck converter (22 × 17 mm) and
a 30 × 20 mm piece of perfboard for the other parts. 86 × 79 × 23 mm with the mounting ears.

| Print | Material | Settings |
|---|---|---|
| `air_box_base`, `air_box_lid`, `air_box_clamp` | ASA or PETG | 0.2 mm layers, 5+ walls, 6+ top and bottom layers, no supports |
| `air_box_gasket`, `air_box_bushings` | TPU | 0.1–0.15 mm layers, 100 % infill, slow |

Screws: 8× M3×12 with M3 nuts, stainless; 6 for the lid, 2 for the clamp.

1. The **L** and **R** ports take the 4 mm sensor cables (supply, ground and signal in each). The **12V GND**
   port takes two separate wires, 2.5 mm thick over the insulation, through the bushing with two holes. The
   spare one-hole bushing is for a 12 V feed in one round 4 mm cable. Other sizes: `CABLE` and `FEED`.
   Inside, join all grounds: 12 V ground, converter IN− and OUT−, both sensors, XIAO GND, resistors, capacitors.
2. Put the clamp plate, then a bushing, on each cable. Feed the cables in, and only then solder. Tighten a zip
   tie around each cable just inside the wall, so it can't be pulled out.
3. Set the converter to 5.0 V, press it into its clips with the IN end towards the cables. Drop the XIAO and
   the perfboard into their corners; the lid holds them. Leave a few cm of slack in the XIAO's wires.
4. Slide two nuts into the slots in the bottom and tighten the clamp evenly until the bushings grip the cables; a small gap under it is normal.
5. Slide six nuts into the slots in the sides, put a little silicone grease on the gasket and tighten the
   lid crosswise until it touches the rim.
6. **Test it before the electronics go in:** short pieces of cable in the bushings, a dry paper towel inside,
   30 minutes under water. The nut slots fill with water; they don't lead inside.

There is no USB opening. To flash the XIAO, take the lid off and lift the XIAO out. Mount the box with
the cables leaving downwards, so water runs off them. Coat the boards with conformal coating (not the
USB connector) and add a small silica gel bag: a warm box that gets splashed sucks in moist air.
