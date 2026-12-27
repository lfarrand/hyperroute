# Local IBIS buffers at two extracted ports

The test uses synthetic data. The two components use different pins of the same package.
The driver uses the package defaults. The receiver uses all three pin overrides.
The board model has a 4 Ω trace, a 2 nH inductor and a 4 pF shunt capacitor.
The load at the receiver terminal is 150 Ω.

## Procedure

Run this command in this directory with Python 3.10 or later and ngspice 42.

```sh
python3 verify.py /path/to/hyperroute /path/to/ngspice
```

## Reference

The separate ngspice deck uses explicit circuit elements and current equations.
It does not read the IBIS file or the PEX file.
Its control pulse changes the weights of two nonlinear currents.
Two resistors give the input clamp currents.
Each package has one resistor, inductor and capacitor.

The two decks use the same linear transition approximation for the specified ramp slopes.
This comparison checks the implementation on these two cases.
It does not establish the accuracy of the approximation for a physical device.

The first three columns in `reference.txt` give the corner and the low and high voltages.
The last two columns give the positive and negative edge delays in seconds.
The low and high samples occur at 0 and 4 ns at the receiver die.
The delay starts at the midpoint of each control transition.
It ends when the die voltage reaches the midpoint of its low and high levels.
The script uses linear interpolation between samples.

The reference step is 0.25 ps. The script also checks 0.5 ps for ngspice and 4, 2 and 1 ps for HyperRoute.
The level error limit is 1% of the supply. The delay error limit is 5% of each reference delay.
The last two steps must agree within 0.5% of the supply for voltage.
The limit for time is 0.5% of the previous delay.

## Results on 26 December 2026

The [measurements](checks.txt) use ngspice 42 and the native solver with GCC 13 on Ubuntu 24.04.
The largest level error was 0.0182% of the supply.
The largest delay error was 0.367231% of the reference delay.
Both errors decreased at each smaller native step for each corner.
At 1 ps, the maximum errors were below 0.007% of the supply and 0.10% of the reference delay.
