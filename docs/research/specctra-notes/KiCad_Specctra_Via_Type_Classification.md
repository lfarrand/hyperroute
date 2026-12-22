# KiCad Specctra Via Type Classification

## Classification Rules (Importer)
| Condition | Type |
|-----------|------|
| Adjacent outer pair (0–1 or N-2..N-1) | MICROVIA |
| Inner-to-inner (`top > 0 && bot < N-1`) | BURIED |
| Outer-to-inner | BLIND |
| Full stack | THROUGH |

Classification is driven solely by the minimum and maximum Specctra layer indices that have `CIRCLE` shapes in the padstack.

## SES Format
The SES via entry is always:
```
(via "Via[top-bot]_diam:drill_um" x y)
```
No additional type field is required. The importer recovers the type from the padstack definition.

## MVP Recommendation
Emit only full-stack through-vias that reuse padstack names already present in the DSN. Partial-span emission (blind/buried/microvia) can be added later by creating padstacks with shapes only on the desired span.
