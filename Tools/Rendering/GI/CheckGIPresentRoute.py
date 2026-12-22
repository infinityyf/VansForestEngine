"""Check every native Present interval in a Play route with detailed profiling closed."""
import json
import math
from pathlib import Path
from CheckGIPlayRoute import cadence, fingerprint


def check(report, intervals_path, route_path, expected_play=True):
    assert report['complete'] and report['detailedProfilerFrames'] == 0
    metadata = report['metadata']
    route = metadata['cameraRoute']
    assert metadata['play'] is expected_play and route['configured'] and route['phase'] == 'complete'
    assert Path(route['source']).resolve() == route_path.resolve()
    assert route['sourceFnv1a64'] == fingerprint(route_path.read_bytes())
    definition = json.loads(route_path.read_text(encoding='utf-8-sig'))
    duration = definition['keys'][-1]['seconds']
    assert math.isfinite(duration) and duration >= 60 and route['durationSeconds'] == duration
    assert route['measurementSecondsApplied'] >= duration and route['measurementFramesApplied'] >= 2
    begin, end = report['beginNs'], report['endNs']
    assert end > begin > 0
    ticks = []
    chunk_index = 0
    rows = [json.loads(line) for line in intervals_path.read_text(encoding='utf-8').splitlines()]
    assert rows and rows[0]['event'] == 'begin'
    assert rows[0]['metric'] == 'successful-vulkan-present-queue-interval'
    for row in rows[1:]:
        assert row['event'] == 'intervals' and row['chunk'] == chunk_index
        assert 1 <= len(row['intervalsNs']) <= rows[0]['chunkSize']
        assert all(isinstance(value, int) and value > 0 for value in row['intervalsNs'])
        if ticks:
            assert row['startNs'] == ticks[-1], 'Lost native Present chunk'
        else:
            ticks.append(row['startNs'])
        for interval in row['intervalsNs']:
            ticks.append(ticks[-1] + interval)
        assert ticks[-1] == row['endNs'], 'Corrupt native Present chunk'
        chunk_index += 1
    assert ticks[0] <= begin and ticks[-1] >= end, 'Native Present output does not cover both measurement boundaries'
    selected = [tick for tick in ticks if begin <= tick <= end]
    samples = [dict(frameIndex=index, presentQueuedNs=tick, presentCount=1) for index, tick in enumerate(selected)]
    result = cadence(samples)
    assert result['seconds'] >= duration, 'Presented measurement does not span the complete route'
    result.update(detailedProfilerFrames=0, nativeIntervalChunks=chunk_index,
                  mode='play' if expected_play else 'preview',
                  boundaryHeadSeconds=(selected[0]-begin)/1e9, boundaryTailSeconds=(end-selected[-1])/1e9,
                  numericalToleranceFPS=1e-10,
                  scope='All successful native Present enqueue intervals inside host route boundaries; no detailed CPU/GPU scopes, not physical scanout timing')
    result['passed'] = result['meanFPS'] >= 60-1e-10 and result['worstFiveSecondFPS'] >= 60-1e-10
    return result
