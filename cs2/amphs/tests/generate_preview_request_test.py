"""Extract production request-only functions; exclude unused engine entry points."""
from pathlib import Path
import os

root = Path(__file__).resolve().parent.parent
item = Path(os.environ.get('AMPHS_PREVIEW_TEST_SOURCE',root/'project/core/features/preview/impl/preview_item.cpp')).read_text(encoding='utf-8')
preview = (root/'project/core/features/preview/impl/preview.cpp').read_text(encoding='utf-8')
state = item[item.index('\t\tstd::atomic_bool g_initialized'):item.index('\t\ttemplate <typename T>')]
# Model asset validation is engine-bound and tested separately with an asset
# provider fixture. Keep the request/protobuf implementation unchanged.
validation_start = state.find('        std::future<status> g_model_validation;')
if validation_start >= 0:
    validation_end = state.index('\t\t// ─── protobuf minimo', validation_start)
    state = state[:validation_start] + state[validation_end:]
request = item[item.index('\tvoid request( const preview::request&'):item.index('\tvoid process_pending')]
copy = item[item.index('\tbool color_override'):item.index('\tvoid release_for_next_request')]
revision = item[item.index('\tstd::uint64_t latest_revision'):item.index('\tresult get_result')]
builder = preview[preview.index('\trequest make_weapon_request'):preview.index('\trequest make_agent_request')]
out = root/'build-clangcl/tests/preview_request_under_test.inc'
out.parent.mkdir(exist_ok=True, parents=True)
out.write_text('namespace features::preview {\n' + builder +
    '\nnamespace item { namespace detail {\n' + state + '\n}\n' + request + copy + revision + '\n}}\n', encoding='utf-8')

gloves=(root/'project/core/features/changer/impl/gloves.cpp').read_text(encoding='utf-8')
gate=gloves[gloves.index('        const auto color_only ='):gloves.index('\t\t// Rebuild through the existing wear-generation')]
(out.parent/'glove_refresh_gate_under_test.inc').write_text(gate.replace('std::chrono::steady_clock::now()', 'now'),encoding='utf-8')
