# The mouse goes the wrong way up and down

**Symptom.** Left and right are right, up and down are swapped, in a port of a program made for a PC, Amiga or SDL mouse.

**Cause.** frank_input_mouse() gives `dy` with up as +, as the PS/2 mouse has it. A USB mouse report, SDL, the PC mouse driver and the Amiga count down as +.

**Fix.** Subtract `dy` from a screen position (`y -= dy`), and negate it for a program that wants the others' sign. Try all four directions after a port: a menu that takes the wheel or the arrows does not show it.

The wheel is the same from every mouse: away from the user is +. A PS/2 mouse itself counts the other way, and earlier versions passed that on: a port that negates the wheel for PS/2 must stop.

**Found in:** frank-fodder, frank-carma, frank-dev, after each moved from its own mouse code to frank-sdk's.
