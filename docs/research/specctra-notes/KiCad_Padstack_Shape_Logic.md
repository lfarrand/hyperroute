# KiCad Padstack Shape Logic

## Export (`makeVia`)
```cpp
PADSTACK* SPECCTRA_DB::makeVia(int aCopperDiameter, int aDrillDiameter,
                                int aTopLayer, int aBotLayer)
{
    double dsnDiameter = scale(aCopperDiameter);
    for (int layer = aTopLayer; layer <= aBotLayer; ++layer)
    {
        SHAPE* shape = new SHAPE(padstack);
        padstack->Append(shape);
        CIRCLE* circle = new CIRCLE(shape);
        shape->SetShape(circle);
        circle->SetDiameter(dsnDiameter);
        circle->SetLayerId(m_layerIds[layer].c_str());
    }
    // name = Via[top-bot]_diam:drill_um
    padstack->SetPadstackId(name);
    return padstack;
}
```

- One `CIRCLE` shape is emitted for every Specctra layer index in the closed range `[top, bot]`.
- Diameter is the copper (annular-ring) diameter.
- Layer ID is the string from the layer map.
- The padstack name encodes the span and the drill diameter.

## Import (`makeVIA`)
The importer:
1. Extracts the drill diameter from the padstack name (value after the colon).
2. Walks every shape and records the lowest and highest Specctra layer indices that contain a `CIRCLE`.
3. Classifies the via from those min/max indices.
4. Calls `SetLayerPair` with the corresponding KiCad layers.

Only circle shapes are supported for vias.

## Clean-room Implications
- **MVP**: Reuse padstack names already present in the DSN. Emit `(via "existing_name" x y)`.
- **Later**: Emit a padstack whose circle shapes exist only on the desired layer indices, using the conventional name format. The SES via entry itself stays identical.
