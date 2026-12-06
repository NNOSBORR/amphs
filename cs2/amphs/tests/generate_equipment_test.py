"""Exercise the actual equipment implementation with a fake engine boundary."""
from pathlib import Path
import os

root = Path(__file__).resolve().parents[1]
source_root = Path(os.environ.get('EQUIPMENT_SOURCE_ROOT', str(root)))
source = (source_root / "project/core/features/changer/impl/equipment.cpp").read_text(encoding="utf-8")
body = source[source.index("namespace features::changer::equipment {"):]
output = root / "build-clangcl/equipment-tests/equipment_impl.inc"
output.parent.mkdir(parents=True, exist_ok=True)
output.write_text('#include <core/features/changer/inventory_binding.hpp>\n' + body, encoding="utf-8")
