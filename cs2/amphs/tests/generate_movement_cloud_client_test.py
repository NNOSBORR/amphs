"""Use the production client verbatim, replacing platform/auth/task dependencies with fakes."""
from pathlib import Path

root = Path(__file__).resolve().parents[1]
source = (root / 'project/utilities/movement_cloud/movement_cloud.cpp').read_text(encoding='utf-8')
for include in ['#include <pch/pch.hpp>', '#include "movement_cloud.hpp"',
                '#include <utilities/session/session.hpp>',
                '#include <utilities/diag.hpp>', '#include <winhttp.h>']:
    assert source.count(include) == 1
    source = source.replace(include, '')
# Keep asynchronous scheduling deterministic while retaining the production
# submit/worker code. Native mapped-DLL tests exercise its exception ABI separately.
assert source.count('std::thread(') == 1
source = source.replace('std::thread(', 'fixture::queued_thread(')
output = root / 'build-clangcl/tests'
output.mkdir(parents=True, exist_ok=True)
(output / 'movement_cloud_client.inc').write_text(source, encoding='utf-8')
