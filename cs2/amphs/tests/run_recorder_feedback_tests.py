"""Compile actual feedback implementation with draw/clock/WinAPI test boundaries."""
from pathlib import Path
import subprocess
root=Path(__file__).resolve().parent.parent
out=root/'build-clangcl/tests/recorder-feedback'
out.mkdir(parents=True,exist_ok=True)
source=(root/'project/core/features/movement/impl/recorder_feedback.cpp').read_text()
body=source[source.index('namespace features::movement::recorder::feedback {'):]
body=body.replace('clock_type::now()','fixture::now()')
(out/'recorder_feedback_body.inc').write_text(body)
subprocess.run(['C:/Program Files/LLVM/bin/clang-cl.exe','/nologo','/std:c++20','/O2','/EHsc','/W4',
    '/I'+str(root/'project'),'/I'+str(out),str(root/'tests/recorder_feedback_test.cpp'),
    '/Fe:'+str(out/'recorder_feedback_test.exe'),'/Fo:'+str(out/'recorder_feedback_test.obj')],cwd=out,check=True)
subprocess.run([str(out/'recorder_feedback_test.exe')],cwd=out,check=True)
