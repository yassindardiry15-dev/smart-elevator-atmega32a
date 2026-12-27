# Smart Elevator — ATmega32A

A three-floor educational embedded systems prototype developed for ECE5206 (Embedded Systems), Department of Computer Engineering, AASTMT, December 2026.

![Physical elevator prototype](prototype.jpg)

## Demonstration
[Watch or download the original project demonstration (muted MP4)](elevator-demonstration-muted.mp4). The recording shows cabin travel between landings; the audio stream has been removed without re-encoding the video.

## Features
- Three active-low IR floor sensors, three floor-selection push buttons and one emergency pause/resume button.
- Nearest-request-first scheduling with a lower-floor tie-break and intermediate floor-2 stopping.
- Timer0 interrupt-based button sampling/debouncing and Timer1 PWM for the geared DC motor.
- 16×2 I2C LCD, common-anode seven-segment indicator and status LED.
- Software travel timeout, missed-sensor handling and diagnostic mode.
- Optional servo-door firmware on PD4, serviced by Timer2.

## Files
| File | Purpose |
|---|---|
| `main.c` | Latest code supplied in the project discussion (641 lines; no servo driver). |
| `servo_variant.c` | Separately generated 721-line servo-integrated variant; compilation and hardware operation not verified. Build it instead of, not alongside, main.c. |
| `Makefile` | AVR-GCC build targets for either variant; default 1 MHz CPU clock. |
| `elevator-demonstration-muted.mp4` | Actual 17.7-second prototype recording, no audio track. |
| `prototype.jpg` | Still frame from the real recording. |

## Connections
| Hardware | AVR port |
|---|---|
| IR floor 1/2/3 | PB0/PB1/PB2 |
| Floor buttons 1/2/3 | PD0/PD1/PD2 (to GND) |
| Emergency button | PD3 (to GND) |
| LCD SCL/SDA | PC0/PC1 |
| H-bridge IN1/IN2 | PC2/PC3 |
| H-bridge ENA (OC1A) | PD5 |
| Seven-segment a–g | PA0–PA6, individual resistors |
| Status LED | PD7, series resistor |
| Servo (variant only) | PD4 |

## Build
Install AVR-GCC and AVR binutils or use Microchip/Atmel Studio with device ATmega32A. In the IDE include exactly one C source in the project. The code defaults to F_CPU=1000000UL; this must match the actual clock and fuse settings.

```sh
make
make servo
```

The resulting HEX file can be flashed using a compatible AVR ISP programmer. Check clock/fuse settings, supply voltage, I/O wiring and motor direction on the unloaded model. The original firmware files are preserved without modification; this environment did not provide avr-gcc or the real hardware, so no new build or physical test is claimed.

## Scope and safety
This is a low-voltage laboratory model, not a passenger elevator or a safety-certified controller. The software emergency button and sensor checks do not replace independent power isolation, mechanical travel stops, braking or interlocks. Diagnostic mode bypasses normal travel limits; supervise it on a secured model. Do not put people or animals in the prototype.
