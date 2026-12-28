// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <cmath>
#include <filesystem>
#include <optional>

#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <STEPControl_Reader.hxx>
#include <Standard_Failure.hxx>
#include <TopoDS_Shape.hxx>

namespace kr {

// STEP uses millimetres after the transfer. Keep the leads below the board out of the height.
std::optional<double> step_top_mm(const std::filesystem::path& file) {
    try {
        STEPControl_Reader reader;
        if (reader.ReadFile(file.string().c_str()) != IFSelect_RetDone || reader.TransferRoots() == 0)
            return {};
        Bnd_Box box;
        BRepBndLib::AddOptimal(reader.OneShape(), box, false, false);
        if (box.IsVoid() || box.IsOpen()) return {};
        const double top = box.CornerMax().Z();
        if (std::isfinite(top) && top > 0) return top;
    } catch (const Standard_Failure&) {
        // A model that the STEP reader cannot use has no known height.
        return {};
    }
    return {};
}

}  // namespace kr
