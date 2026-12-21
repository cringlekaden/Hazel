"""Focused Slang upgrade gate. No DXC, GLSL comparison or Vulkan driver required."""
from pathlib import Path
import json
import shutil
import sys
import tempfile

import compile as fixture
from run import verify, exe, root

sys.path.insert(0, str(root/'scripts'))
from internal.slang_toolchain import compiler
from internal.shader_interface import check_structured


def main():
    fixture.slang = compiler()
    with tempfile.TemporaryDirectory(prefix='hazel-slang-') as scratch:
        work = Path(scratch)
        fixture.out = work
        fixture.probes()
        libraries = fixture.build('slang')
        # Scene.h retains the independent host alignment, offsets and signed lane checks.
        rows = dict(kind='structured', access='read', metalBuffer=1, metalAlignment=4,
                    set=1, binding=1, stride=96, members=[
                        ['position','vec4',0], ['uv','vec4',16], ['world','vec4',32],
                        ['map','vec4',48], ['surface','vec4',64], ['keys','ivec4',80]])
        check_structured('rows', rows, json.loads((libraries/'consumeCS.json').read_text()),
                         json.loads((libraries/'consumeCS.layout').read_text()))
        shutil.copyfile(work/'pagesCS.metallib', libraries/'pagesCS.metallib')
        shutil.copytree(root/'examples/RenderingReference/Assets/Native/Direct_v1', work/'Native')
        verify(work, exe, '--shader-eval', libraries, work/'Native', work/'replay',
               MTL_DEBUG_LAYER='1', MTL_SHADER_VALIDATION='1', MTL_DEBUG_LAYER_ERROR_MODE='assert',
               MTL_DEBUG_LAYER_WARNING_MODE='nslog')


if __name__ == '__main__':
    main()
