# KiCad Specctra DSN Layer Mapping

## Overview
KiCad’s Specctra exporter builds a bidirectional mapping between KiCad copper layers and Specctra layer indices. The mapping is strictly physical top-to-bottom order.

## buildLayerMaps
```cpp
void SPECCTRA_DB::buildLayerMaps(BOARD* aBoard)
{
    m_layerIds.clear();
    LSET layerset = LSET::AllCuMask(aBoard->GetCopperLayerCount());
    int pcbLayer = 0;
    for (PCB_LAYER_ID kiLayer : layerset.CuStack())
    {
        m_kicadLayer2pcb[kiLayer] = pcbLayer;
        m_pcbLayer2kicad[pcbLayer] = kiLayer;
        m_layerIds.push_back(TO_UTF8(aBoard->GetLayerName(kiLayer)));
        pcbLayer++;
    }
}
```

- `CuStack()` returns copper layers in physical top-to-bottom order.
- Specctra index 0 = top copper layer (normally `F.Cu`).
- Specctra index \(N-1\) = bottom copper layer (normally `B.Cu`).
- `m_layerIds[pcbNdx]` stores the layer name string used as `layer_id` on shapes.
- Bidirectional maps:
  - `m_kicadLayer2pcb[kiLayer]` → Specctra index
  - `m_pcbLayer2kicad[pcbNdx]` → KiCad `PCB_LAYER_ID`

## Clean-room Requirements
A clean-room parser/writer must reproduce the same top-to-bottom ordering and use the layer names that appear in the DSN `structure` section as `layer_id` values on padstack shapes.
