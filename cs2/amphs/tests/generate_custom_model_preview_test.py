"""Extract only the production asset gate; the fixture supplies asset I/O."""
from pathlib import Path
root = Path(__file__).resolve().parent.parent
source = (root / 'project/core/features/preview/impl/preview_item.cpp').read_text(encoding='utf-8')
start = source.index('        status validate_model(')
end = source.index('\t\t// ─── protobuf minimo', start)
out = root / 'build-clangcl/tests'
out.mkdir(parents=True, exist_ok=True)
(out / 'custom_model_validation_under_test.inc').write_text(source[start:end], encoding='utf-8')
panorama = (root / 'project/core/features/preview/impl/preview_panorama.cpp').read_text(encoding='utf-8')
publication_start = panorama.index('\t\t\tg_promoted_generation.store( generation,')
publication_end = panorama.index('\n\t\t\tif ( previous )', publication_start)
publication = panorama[publication_start:publication_end]
frame_start = panorama.index('\tpreview::frame get_frame( )')
frame_end = panorama.index('\n\tpreview::status get_status( )', frame_start)
(out / 'custom_model_visibility_under_test.inc').write_text(
    'void publish_revision(std::uint64_t build_revision) {\nconst unsigned generation=1;\nusing namespace detail;\n' +
    publication + '\n}\n' + panorama[frame_start:frame_end], encoding='utf-8')
capture_start = panorama.index('            if (slot == -424243)')
capture_end = panorama.index('\t\t\tif (g_loadout_bridge_armed', capture_start)
(out / 'custom_model_capture_under_test.inc').write_text(
    'void capture_probe(const char* item_id,int slot,void* panel) {\nusing namespace detail;\n' +
    panorama[capture_start:capture_end] + '\n}\n', encoding='utf-8')
