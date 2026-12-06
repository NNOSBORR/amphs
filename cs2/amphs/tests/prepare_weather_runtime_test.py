"""Compile the real weather implementation against a recording engine boundary."""
from pathlib import Path
root = Path(__file__).resolve().parents[1]
header = (root/'project/core/features/world/world.hpp').read_text()
weather_class = header[header.index('    class weather'):header.index('    class scene')]
# Expose only state for advancing retry deadlines without sleeping in tests.
weather_class = weather_class.replace('private:', 'public:')
body = (root/'project/core/features/world/impl/weather.cpp').read_text()
body = '\n'.join(line for line in body.splitlines() if not line.startswith('#include'))
body = body.replace('sky_lightning::seconds_now()', 'fixture::lightning_time')
fixture = (root/'tests/weather_runtime_fixture.cpp').read_text()
fixture = fixture.replace('// PRODUCTION_CLASS', 'namespace features::world {\n' + weather_class + '\n}')
fixture = fixture.replace('// PRODUCTION_BODY', body)
out = root/'build-clangcl/weather-tests'
out.mkdir(parents=True, exist_ok=True)
(out/'weather_runtime_test.cpp').write_text(fixture)
