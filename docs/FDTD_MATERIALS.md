# Tests of passive field materials (item 919)

The tests ran on an Apple M1 Max on 2027-01-01. The base was
`13ccc4dfb756507ea5ead2422ae0d3c07f9b932f`. The Release build used Apple
Clang 21, `-ffp-contract=off`, `KR_WERROR=ON` and `KR_FDTD_METAL=ON`.
These are accuracy and repeatability checks. They do not measure speed.

## Repeat the checks

Build the tests with the same settings. Run `kr_tests "[material],[fdtd_metal]"`
on a Mac with an Apple GPU. Use `kr_tests "[material]"` for a CPU build.
The [native tests](../tests/test_fdtd_materials.cpp) print the plane wave,
ferrite and port results. The [material tests](../tests/test_phase_cz_cx_fdtd_materials_keymaps.cpp)
print the fit, decay, slab and arrival results. The
[radiation test](../tests/test_fdtd_radiation.cpp) uses a shield around
the port to check the loss balance.

## Conductor loss

The test used 35 micrometres of copper at 58 MS/m. The roughness height
was 0.8 micrometres. The Huray sphere radii were 1.2 and 0.3 micrometres.
Their surface ratios were 1.1 and 0.25. The fit used 16 poles.
The table gives maximum relative errors in percent. The impedance check
used 4,097 frequencies from 100 MHz to 40 GHz. The parallel plate test
measured attenuation from the decrease in energy at 0.1, 1, 10 and 40 GHz.

| Surface | Resistance | Reactance | Attenuation |
| --- | ---: | ---: | ---: |
| Smooth | 0.02423 | 0.04615 | 0.14325 |
| Hammerstad-Jensen | 0.04722 | 0.03865 | 0.11203 |
| Groisse | 0.05658 | 0.04156 | 0.09538 |
| Huray | 0.04672 | 0.04717 | 0.10530 |

Each isolated surface, the magnetic medium, the dielectric and the combined
fixture ran for 10,000 steps. No step increased the stored energy. The
relative error in stored energy plus heat was 7.78e-16 or less for the
combined fixture. The maximum absolute S11 in the combined broadband
gap test was 0.031916. The relative power balance error was below 1.2e-15.
The broadband two-port test also checked that the largest singular value
did not exceed one.

## Magnetic and dielectric media

The slab had a relative permeability of 4 and relative permittivity of 1.
Reflection was 0.334435 and transmission was 1.33481. The expected electric
field ratios were 1/3 and 4/3. The speed was 0.496032 times the vacuum
speed. The expected ratio was 0.5. At 5, 10 and 15 GHz the ferrite test
gave a maximum complex transfer error of 0.001404 and a maximum relative
impedance error of 0.00219%.

The dielectric test used a relative permittivity of 4.2 and a loss tangent
of 0.018 at 2 GHz. The eight-pole fit covered 100 MHz to 40 GHz. Against
the continuous logarithmic spectrum, the maximum errors were 0.0102%
for the real part and 0.394% for the loss tangent. The plane wave test
removed the known Yee difference factors. At 0.1, 0.5, 2, 10 and 40 GHz
the maximum errors were 0.0106% and 0.372%.

The pulse probe was 60 cells from the source. Samples 0 through 59 were
exactly zero. The largest magnitude before the vacuum travel time was
3.57347e-37 for a peak of 0.14133. The test limit is 1e-30. The discrete
stencil can reach the probe before the continuous vacuum travel time.
This check does not establish exact zero up to that time. The solver
does not suppress small samples.

## Repeatability

The scalar CPU, NEON and live Metal results agreed byte for byte. The
native test ran each backend three times at each worker setting, 1 and 4.
The worker setting controls CPU work. Metal uses GPU dispatch.
The SHA-256 of the final fields, traces and energy history was
`27ea21195ee60d4df9b2bada59c187b618d9fed3ad2c83f48b7fb33153074329`.
The independent fixture with field probes and complex S11 gave
`752f4b20662f461c5f35b4b862032d55cebdbc879ff9133faeb63b3be58b43e9`.

A separate build of the base CPU and port sources produced the same
4,205,515 bytes as the new build. The comparison used 2,400 steps each
for the single Debye port, the conductivity port and the PEC pulse.
It included fields, energy samples and both port JSON records.
The SHA-256 was `b50bc802f326f5d8d351e6e491989fe06ab94ec2c0695b3df6c9a9a70708af2b`.

These fixtures do not establish accuracy for other meshes or materials.
See the [operating limits](USER_GUIDE.md#set-the-materials-for-a-3d-field-calculation).
