# Material library checks (item 940)

## Data limits

The [library](../src/multiphysics_materials.cpp) contains 19 records.
Each record gives its source, process form and redistribution licence.
Each property gives an absolute uncertainty in its own unit.
The uncertainty is an assumption for initial calculations. The tests
check the data structure and calculations. They cannot qualify a lot
of material or confirm the accuracy of a supplier's data.

- The copper conductivity model uses the IEC 60028 coefficient at 20 C.
  The plated copper model uses a resistivity of 2.6 microohm cm for the
  specified deposit. It assumes the same temperature coefficient as bulk
  copper. Both thermal conductivity estimates use the Wiedemann-Franz
  relation `k = 2.44e-8 * sigma * T` at each point. The range is 293.15
  to 373.15 K. Replace these estimates with data for the actual foil.
- The copper heat capacity values use the NIST solid copper Shomate
  equation. The table gives the nearest J/(kg K) at 50 K intervals.
- The silicon stiffness values use cubic symmetry in the crystal axes.
  The BT data give separate expansion coefficients below and above the
  transition. The data do not specify the shape of the transition.
  A request for a continuous BT curve returns `property_absent`.
- The [epoxy coupon](../examples/materials.json) is a separate test
  record. It supplies synthetic data for cure, moisture diffusion,
  dielectric loss, thermal expansion and two relaxation terms. Do not
  use the coupon to specify a production material.

## Calculation checks

On 1 January 2027 the [tests](../tests/test_multiphysics_materials.cpp)
ran on an Apple M1 Max with Apple Clang 21.0.0. The Release build used
`-ffp-contract=off`. GCC 16.2 also compiled the changed C++ files.
The standalone test executable ran with the macOS network sandbox
set to deny all network access. After the linker removed unused code,
the executable had no socket or name resolution imports.

The coupon test used each integer temperature from 300 to 400 K.
At 3 GHz and a cure fraction of 0.75, the Dk reference was
`4.75 + (T - 300) / 100`. The maximum absolute error was zero.
For log-log interpolation the diffusion reference was `T * T * 1e-16`
in square metres per second. The maximum relative error was
`2.665e-15`. Both limits were `1e-12`. The two linear expansion
segments met at 350 K at a coefficient of `2e-5` per kelvin.

The FDTD test compared the selected coupon with an explicit eight-pole
fit at 5 GHz over 1 to 9 GHz. The final fields and energy samples were
identical in three runs each with one and four workers. The JSON round
trip also gave identical bytes for each worker count.

## Comparison with the default inputs

The base was `907ee9bed7ec4188839c11b8057680df9c7a1dc3`.
The comparison used the existing fixtures without a material selection.

| Fixture | Output in the comparison |
| --- | --- |
| Copper strip, 4 A, 20 C, 500 micrometre cells | Coupled thermal DC report in JSON |
| Microstrip at 1 MHz, 1 GHz and 10 GHz | Stackup JSON, impedance and both loss terms |
| Single ply with a BGA | Top CTE and the first diagonal entries of the extension and bending matrices |
| Parallel plates, 100 steps | Field, trace and energy digests for the CPU and broadband material solves |

Both builds gave the same 8,743 bytes in all three runs at each FDTD
worker count. The SHA-256 was
`b2cefc9e64c9705738f4af175b3032e8c6919408679267df3643ae26bb002214`.
This comparison applies only to these fixtures.

See the [selection procedure](USER_GUIDE.md#select-material-data-for-a-calculation).
