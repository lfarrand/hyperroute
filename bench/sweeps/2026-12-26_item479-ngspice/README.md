# Item 479. Optional ngspice analyses

26 December 2026. The test used ngspice 42 with SPARSE on Linux.
The HyperRoute build used Clang 18 with warnings as errors.
The test used no board and made no change to routes.

## Reproduce the checks

Put ngspice 42 on PATH. Run the commands from the root of the repository.
Use the path to your build directory in place of `build`.

```sh
KR_TEST_NGSPICE=1 build/tests/kr_tests '[spice_sim]'
python3 bench/sweeps/2026-12-26_item479-ngspice/verify.py build/hyperroute
```

[verify.py](verify.py) contains the HyperRoute inputs and the independent ngspice decks.
The reference decks use the ngspice `print` command.
HyperRoute reads the raw file and writes JSON.
The check compares complex values at 1 kHz and the RC pole in rad/s.
The complex error also bounds the error in magnitude.

## Results

| Quantity | HyperRoute | Independent deck | Absolute error |
| --- | ---: | ---: | ---: |
| S11 | 0.3333333333 | 0.3333333333 | 3e-13 |
| S21 | 0.6666666667 | 0.6666666667 | 3e-13 |
| RC pole (rad/s) | −1000 | −1000 | 0 |
| H2 (V) | −1.036069179e-4 + j1.14683848e-5 | −1.036069179e-4 + j1.14683848e-5 | 3e-17 |
| H3 (V) | 1.922774704e-6 − j5.967060261e-7 | 1.922774704e-6 − j5.967060261e-7 | 0 |

The table rounds the values. The errors use the full output precision.
The 50 ohm series resistor between two 50 ohm ports gave S11 and S21 within 0.001 of 1/3 and 2/3.
The pole and both harmonics met the 1% limit.
The diode circuit has a 0.6 V bias, a 10 mV drive and a 10 nF load.

The C++ cases reverse the ports of an asymmetric circuit. S11 changed from −0.2 to +0.2.
A controlled source gave S12 = 0 and S21 = −0.5.

A linear circuit gave a valid zero harmonic. A request for zeros alone on the RC circuit gave no roots.
HyperRoute reported `failed` and exit code 4. An empty PATH gave `unavailable` and exit code 4 for each analysis.
Neither error gave samples or a pass.
