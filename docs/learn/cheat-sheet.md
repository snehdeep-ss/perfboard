# Cheat sheet: numbers worth knowing

Typical values, not limits: every factory and every design has its own. Grows with each chapter.

## Sizes (chapter 0)
| Thing | Typical |
|---|---|
| Human hair, for scale | 0.07 mm |
| Signal track width | 0.15–0.25 mm |
| Power track width | 0.5–2 mm or more |
| Clearance between copper | 0.1–0.2 mm |
| Via | 0.3 mm hole, 0.6 mm copper ring |
| Board thickness | 1.6 mm |
| Copper thickness ("1 oz") | 0.035 mm |
| Small resistor/capacitor | 0402 = 1.0 × 0.5 mm; 0201 = 0.6 × 0.3 mm |
| BGA ball spacing | 0.4–1.0 mm |

## Layers by product (chapter 0)
| Product | Copper layers |
|---|---|
| Simple gadget, audio kit | 2 |
| Wi-Fi / IoT device | 4 |
| Small computer carrier (HDMI, PCIe) | 6 |
| Phone | 10+ |
| Server motherboard | 16–30+ |

## Rules of thumb (chapter 0)
- **Bandwidth of an edge ≈ 0.35 ÷ rise time.** 1 ns rise → about 350 MHz.

## Part labels (reference designators, chapter 0)
| Letters | Part |
|---|---|
| R | resistor |
| C | capacitor |
| L | inductor (coil) |
| D, LED | diode, light-emitting diode |
| Q | transistor |
| U | chip or module |
| J, P | connector |
| SW | switch, button |
| F | fuse |
| Y, X | crystal |
| TP | test point |

## Electricity (chapter 1)
| Thing | Value |
|---|---|
| Ohm's law | V = I × R |
| Power | P = V × I = I² × R = V² / R |
| Divider | Vout = Vin × R2 / (R1 + R2) |
| Standard copper ("1 oz", 35 µm) | about 0.5 mΩ per square (a square = as long as wide) |
| Small resistor power limits | 0402: 1/16 W · 0603: 1/10 W · 0805: 1/8 W (typical) |
| 3.3 V logic input | below about 1 V reads 0, above about 2.3 V reads 1 |
| USB | 5 V; 0.5–0.9 A classic, 1.5 or 3 A on USB-C, up to 20 V (48 V) with Power Delivery |
| Lithium-ion cell | 4.2 V full, about 3.6–3.7 V typical, cut off near 3.0 V; an 18650 holds 2,500–3,500 mAh |
| Battery life | capacity (mAh) ÷ average current (mA) = hours |
| Switcher vs linear | a switcher is about 90 % efficient; a linear regulator wastes (Vin − Vout) × I |

## Capacitors and inductors (chapter 2)
| Thing | Value |
|---|---|
| Capacitor | Q = C × V; I = C × dV/dt; impedance 1 / (2π f C) |
| Inductor | V = L × dI/dt; impedance 2π f L |
| Time constant | τ = R × C (63 % after 1 τ, 95 % after 3) |
| RC low-pass corner | f = 1 / (2π R C) |
| LC resonance (and a capacitor's self-resonance with its ESL) | f = 1 / (2π √(L C)) |
| Inductance of a thin track | roughly 0.5–1 nH per mm (less right over a plane) |
| ESL of a small ceramic capacitor | about 0.3–1 nH, plus its pads and vias |
| 100 nF with 0.5 nH | best near 22 MHz; 10 µF with 1 nH: near 1.6 MHz |
| Supply dip from a burst | ΔV = I × t / C (100 mA for 10 ns from 100 nF: 10 mV) |
| Series resistor to tame ringing | typically 22–33 Ω at the driver |

## Return current (chapter 3)
| Thing | Value |
|---|---|
| Fast return current (from about 100 kHz up) | flows right under its track |
| Spread under a track at height h | half within ±h, about 80 % within ±3h |
| Ground shift | current × shared copper resistance (1 A × 10 mΩ = 10 mV) |
| Ground bounce | inductance × dI/dt (2 nH × 100 mA/ns = 0.2 V) |
| The rule | keep every loop small; don't route fast signals across gaps in their reference plane |

## Placement and routing (chapters 9, 10)
| Thing | Value |
|---|---|
| One-Air-Max's rules | track 0.25 mm, gap 0.1 mm, via 0.8 mm |
| Room for one track in a lane | 0.45 mm (0.25 + 2 × 0.1) |
| Room for two tracks in a lane | 0.8 mm (2 × 0.25 + 3 × 0.1) |
| Room for one via | 1.0 mm (0.8 + 2 × 0.1) |
| Ways to seat 191 parts | a number with 355 digits |
| Orders for 492 connections | a number with 1,113 digits |
| Our search's speed | about 1 million tries a second, per core |
| The search on One-Air-Max | about 12 s |
| Freerouting on One-Air-Max | about 5 to 37 min |
| Freerouting's rip-up price | 100 × the pass number, by default |
| One-Air-Max, the engineer | 0 unrouted, 410 vias (208 ground), 3,704 mm |
| One-Air-Max, same seats, Freerouting | 9 unrouted, 130 vias, 4,435 mm |
| One-Air-Max, our seats, Freerouting | middle run: 8 unrouted, 227 vias, 5,161 mm |
| The mixer, the engineer | 0 unrouted, 29 vias, 1,959 mm |
| The mixer, same seats, Freerouting | 5 unrouted, 69 vias, 2,461 mm |

