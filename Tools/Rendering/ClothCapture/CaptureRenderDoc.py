"""Run with qrenderdoc --python, using the installed RenderDoc Python API.

Captures an existing project through the application and RenderDoc API;
does not add screenshots, debug passes or automation branches to the renderer.
CLOTH_CAPTURE_EDITOR, CLOTH_CAPTURE_ENGINE and CLOTH_CAPTURE_OUTPUT are required.
CLOTH_CAPTURE_READY_MARKER optionally selects an existing log milestone.
The helper process exits after recording the capture; the editor auto-closes.
"""
import json
import os
from pathlib import Path
import time
import traceback

import renderdoc as rd

output = Path(os.environ['CLOTH_CAPTURE_OUTPUT'])
output.mkdir(parents=True, exist_ok=True)
log = output / 'renderdoc-capture.json'
launched_at = time.time()
state = {'status': 'starting'}
ready_marker = os.environ.get('CLOTH_CAPTURE_READY_MARKER', 'Scene ready')
state['ready_marker'] = ready_marker
target = None
exit_code = 1


def publish():
    log.write_text(json.dumps(state, indent=2), encoding='utf-8')


try:
    publish()
    options = rd.CaptureOptions()
    options.apiValidation = True
    result = rd.ExecuteAndInject(os.environ['CLOTH_CAPTURE_EDITOR'],
                                os.environ['CLOTH_CAPTURE_ENGINE'], '', [],
                                str(output / 'ClothCapture'), options, False)
    state['launch'] = str(result.result)
    if result.result != rd.ResultCode.Succeeded:
        raise RuntimeError('RenderDoc could not launch the project')
    target = rd.CreateTargetControl('', result.ident, 'ClothCaptureValidation', True)
    if target is None:
        raise RuntimeError('RenderDoc target connection failed')
    state.update(status='warming up', ident=result.ident)
    publish()
    start = time.monotonic()
    triggered = False
    ready_at = None
    warmup_capture = None
    engine_log = Path(os.environ['LOCALAPPDATA']) / 'ForestEngine/Tools/Logs/ForestEngine.log'
    timeout = float(os.environ.get('CLOTH_CAPTURE_TIMEOUT_SECONDS', '150'))
    while time.monotonic() - start < timeout:
        if ready_at is None and time.monotonic()-start >= 30 and engine_log.exists():
            # Project startup takes a directory, not its ForestProject.json file.
            # A captured editor selector is not a material-rendering result.
            # 启动日志可能被独占写入；只接受本次启动后的就绪记录。
            try:
                ready = engine_log.stat().st_mtime >= launched_at and ready_marker in engine_log.read_text(encoding='utf-8', errors='replace')
            except OSError:
                ready = False
            if ready:
                ready_at = time.monotonic()
                state['status'] = 'scene ready; warming lighting'
                publish()
        if not triggered and ready_at is not None and time.monotonic()-ready_at >= 15:
            target.TriggerCapture(1)
            triggered = True
            state['status'] = 'capture requested'
            publish()
        message = target.ReceiveMessage(None)
        if message.type == rd.TargetControlMessageType.NewCapture:
            # The engine sets its own capture template, so separate editor runs
            # can produce the same frame number. Retain each completed capture
            # in this case's evidence directory before another run can replace it.
            source = Path(message.newCapture.path).resolve()
            destination = (output / source.name).resolve()
            if destination.parent != output.resolve():
                raise RuntimeError('Capture destination escaped the evidence directory')
            if source != destination:
                if destination.exists():
                    raise RuntimeError('Refusing to overwrite an existing retained capture')
                source.replace(destination)
            if message.newCapture.frameNumber < 32:
                # Cold pipeline creation can stall the first rendered frame
                # for minutes after Scene ready. Start the lighting warm-up
                # after that frame actually completes, then capture again.
                if warmup_capture is not None and warmup_capture != destination:
                    warmup_capture.unlink()
                warmup_capture = destination
                ready_at = time.monotonic()
                triggered = False
                state.update(status='first rendered frame completed; warming lighting',
                    warmup_frame=message.newCapture.frameNumber)
                publish()
                continue
            state.update(status='captured', path=str(destination),
                         frame=message.newCapture.frameNumber)
            if warmup_capture is not None and warmup_capture != destination:
                warmup_capture.unlink()
            publish()
            exit_code = 0
            break
        if message.type == rd.TargetControlMessageType.Disconnected:
            raise RuntimeError('Editor disconnected before the capture completed')
        time.sleep(.1)
    if exit_code:
        raise RuntimeError('Timed out waiting for a RenderDoc capture')
except Exception:
    state.update(status='failed', error=traceback.format_exc())
    publish()
finally:
    if target is not None:
        target.Shutdown()
    # This is a disposable CLI-launched qrenderdoc helper, not the user's UI.
    os._exit(exit_code)
