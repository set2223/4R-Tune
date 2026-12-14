"""Check overlay lifetime ordering and prepare the teardown fixture."""

from pathlib import Path
import sys


SOURCE = Path(__file__).resolve().parents[2] / "source"


def definition(file, signature):
    source = (SOURCE / file).read_text(encoding="utf-8")
    start = source.index(signature)
    opening = source.index("{", start)
    depth = 1
    for pos in range(opening + 1, len(source)):
        if source[pos] == "{":
            depth += 1
        elif source[pos] == "}":
            depth -= 1
            if not depth:
                return source[start:pos + 1]
    raise ValueError(signature)


run = definition("main.cpp", "bool runOverlay()")
render_loop = definition("main.cpp", 'logLine("enter input/render loop");')
after_render = run.index(render_loop) + len(render_loop)
assert run[after_render:].lstrip().startswith("platform.restoreInput();")
assert run.index("if (!fontReady)") < run.index("if (!platform.captureInput())")
assert "return true;" in definition("main.cpp", "if (!fontReady)")
assert run.index("Renderer renderer") < run.index("ProgressiveScratch progressiveScratch")
assert run.index("ProgressiveScratch progressiveScratch") < run.index("std::unique_ptr<MediaWorker>")
assert "threadWaitForExit" in definition("media_worker.cpp", "MediaWorker::~MediaWorker()")
assert "threadWaitForExit" in definition("tune_client.cpp", "TuneClient::~TuneClient()")
main = definition("main.cpp", "int main()")
assert main.index("stage1::runOverlay()") < main.index("if (envHasNextLoad())")
assert "restoreInput();" in definition("platform.cpp", "Platform::~Platform()")
print("Overlay lifecycle: font guard before capture, restore input immediately after render, worker joins before borrowed scratch, teardown before loader handoff PASS")

out = Path(sys.argv[1])
out.write_text("\n\n".join((
    definition("platform.cpp", "void Platform::restoreInput()"),
    definition("renderer.cpp", "Renderer::~Renderer()"),
)), encoding="utf-8")
