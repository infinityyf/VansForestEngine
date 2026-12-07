"""Summarize real native crowd observations without promoting missing coverage to a pass."""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path

CROWD_ACTIVITIES = ('bus', 'chat', 'jog', 'sit', 'sweep')
SUPPORTED_ACTIVITIES = CROWD_ACTIVITIES + ('cashier','office','reception')


def analyze(path, expected_activities=None, require_dialogue=False):
    expected = tuple(CROWD_ACTIVITIES if expected_activities is None else expected_activities)
    if not expected or len(set(expected)) != len(expected) or not set(expected).issubset(SUPPORTED_ACTIVITIES):
        raise ValueError('Expected a nonempty unique list of supported crowd activities')
    full_suite = set(expected) == set(CROWD_ACTIVITIES)
    assert path.stat().st_size <= 256 * 1024 * 1024
    events = Counter()
    aliases = Counter()
    completed = Counter()
    purpose_changes = Counter()
    purposes = {}
    final_residents={}
    previous_position = {}
    displaced = set()
    active_residents = set()
    maximum_active_count = 0
    progress = defaultdict(set)
    coverage = {}
    ready = complete = None
    diagnostics = []
    chat_animations = set()
    moving_run = False
    warmup_probes = []
    site_surface_probes = []
    native_geometry=None;candidate_results=None
    dialogue_bodies=[];dialogue_returns=[]
    def native(motion, playback):
        nonlocal moving_run, maximum_active_count
        maximum_active_count = max(maximum_active_count, sum(item.get('active') is True for item in motion))
        for item in motion:
            resident = item['id']
            if item.get('active'):
                active_residents.add(resident)
            position = (item['x'], item['y'], item['z'])
            previous = previous_position.get(resident)
            if previous is not None and sum((a-b)**2 for a, b in zip(position, previous)) > .0001:
                displaced.add(resident)
            previous_position[resident] = position
        motion_by_id = {item['id']:item for item in motion}
        for item in playback:
            alias = item['animation']
            aliases[alias] += 1
            progress[(item['id'], alias)].add(round(item['normalized_time'], 4))
            if item['state'] == 'completed':
                completed[alias] += 1
            if alias.startswith(('Talk', 'Listen')) and item['state'] == 'playing':
                chat_animations.add('Talk' if alias.startswith('Talk') else 'Listen')
            state = motion_by_id.get(item['id'], {})
            if alias == 'Run' and state.get('speed_meters_per_second', 0) >= 2.2 and state.get('active'):
                moving_run = True
    with path.open(encoding='utf-8-sig') as stream:
        for line in stream:
            if not line.strip():
                continue
            row = json.loads(line)
            kind, data = row['kind'], row['data']
            events[kind] += 1
            if kind == 'ready':
                ready = row
                diagnostics.append(data['nativeDiagnostics'])
            elif kind == 'complete':
                complete = row
                diagnostics.append(data['nativeDiagnostics'])
            elif kind == 'activity_observed':
                coverage[data['activity']] = data
            elif kind == 'resident_change':
                resident = data['resident']
                final_residents[resident['id']]=resident
                if resident['id'] in purposes and purposes[resident['id']] != resident['purpose']:
                    purpose_changes[resident['id']] += 1
                purposes[resident['id']] = resident['purpose']
                native([data['nativeMotion']], [data['nativePlayback']])
            elif kind == 'snapshot':
                native(data['nativeMotion'], data['nativePlayback'])
                diagnostics.append(data['nativeDiagnostics'])
            elif kind == 'warmup_probe':
                native(data['nativeMotion'], [])
                camera = data.get('camera', {})
                actual, requested = camera.get('resolvedPosition'), camera.get('requestedViewpoint')
                separation = (sum((actual[axis]-requested[axis])**2 for axis in ('x', 'y', 'z'))**.5
                              if actual and requested and camera.get('resolvedAvailable') else None)
                warmup_probes.append(dict(index=data['index'], game_seconds=row['elapsedGameSeconds'],
                    active_count=data['activeCount'], native_resident_samples=len(data['nativeMotion']),
                    player=camera.get('player'), resolved_camera=actual,
                    requested_viewpoint=requested, resolved_to_viewpoint_meters=separation))
            elif kind == 'site_surface_probe':
                site_surface_probes.append(data)
            elif kind == 'native_geometry':native_geometry=data
            elif kind == 'native_candidates':candidate_results=data
            elif kind == 'dialogue_body':dialogue_bodies.append(data)
            elif kind == 'dialogue_returned_to_work':dialogue_returns.append(data)
    assert ready and complete, 'Incomplete QA lifecycle; preserve JSONL and engine log as failure evidence'
    mode = ready['runMode']
    missing = sorted(set(CROWD_ACTIVITIES) - set(coverage))
    missing_expected = sorted(set(expected) - set(coverage))
    project = complete['data'].get('project') or {}
    counters = project.get('counters', {})
    terminal = complete['data'].get('safeExit', {})
    safe = {kind:terminal.get(kind, {}).get('passed') is True for kind in ('sit', 'sweep')}
    ready_native_count = ready['data']['nativeDiagnostics'].get('resident_count')
    def plans_finished(kind,count):
        residents=[r for r in final_residents.values() if r['kind']==kind]
        return len(residents)==count and all(r['phase']=='finished' for r in residents)
    functional_gates = dict(
        five_activities_observed=not missing,
        chat_talk_and_listen_observed=chat_animations == {'Talk', 'Listen'},
        native_run_with_actual_speed=moving_run,
        queue_departures_at_least_one=counters.get('queueDepartures', 0) >= 1,
        chat_completed_at_least_one=counters.get('chatCompleted', 0) >= 1,
        sit_completed_at_least_one=counters.get('sitCompleted', 0) >= 1,
        sweep_completed_at_least_one=counters.get('sweepCompleted', 0) >= 1,
        assigned_matches_ready_native_200=counters.get('assigned') == ready_native_count == 200,
        bridge_errors_zero=counters.get('bridgeErrors') == 0,
        motion_rejections_zero=counters.get('motionRejected') == 0,
        playback_rejections_zero=counters.get('playbackRejected') == 0)
    functional_gates.update(bus_plans_finished=plans_finished('bus',3),
        jog_plans_finished=plans_finished('jog',2),sit_plans_finished=plans_finished('sit',2),
        sweep_plans_finished=plans_finished('sweep',2),chat_plans_finished=plans_finished('chat',2))
    targeted_gates = {}
    if not full_suite and not mode.startswith('timing_'):
        for name in ('assigned_matches_ready_native_200', 'bridge_errors_zero',
                     'motion_rejections_zero', 'playback_rejections_zero'):
            targeted_gates[name] = functional_gates[name]
        targeted_gates['expected_activities_observed'] = not missing_expected
        targeted_gates['native_active_residents_observed'] = bool(active_residents)
        activity_gate_names = {
            'bus': ('queue_departures_at_least_one','bus_plans_finished'),
            'chat': ('chat_talk_and_listen_observed', 'chat_completed_at_least_one','chat_plans_finished'),
            'jog': ('native_run_with_actual_speed','jog_plans_finished'),
            'sit': ('sit_completed_at_least_one','sit_plans_finished'),
            'sweep': ('sweep_completed_at_least_one','sweep_plans_finished')}
        for activity in expected:
            for name in activity_gate_names.get(activity,()):
                targeted_gates[name] = functional_gates[name]
        if set(expected)&{'cashier','office','reception'}:
            targeted_gates['work_cycles_advanced']=counters.get('workCycles',0)>0
    result = dict(run_mode=mode, lifecycle_complete=True,
        expected_activities=list(expected), missing_expected_activities=missing_expected,
        full_suite_validation_requested=full_suite and not mode.startswith('timing_'),
        targeted_gates=targeted_gates,
        all_targeted_gates_passed=all(targeted_gates.values()) if targeted_gates else None,
        observed_game_seconds=complete['elapsedGameSeconds'], completion_reason=complete['data']['reason'],
        event_counts=dict(events), observed_activities=sorted(coverage), missing_activities=missing,
        final_resident_phases={str(id):dict(kind=r['kind'],phase=r['phase'])for id,r in final_residents.items()},
        all_five_activities_observed=not missing, chat_talk_and_listen_observed=chat_animations == {'Talk', 'Listen'},
        native_run_with_actual_speed=moving_run, native_alias_sample_counts=dict(aliases),
        warmup_probes=warmup_probes,
        site_surface_probes=site_surface_probes,
        dialogue_bodies=dialogue_bodies,dialogue_returns=dialogue_returns,
        native_nonloop_completed_samples=dict(completed), residents_with_native_displacement=len(displaced),
        maximum_native_active_count=maximum_active_count, native_active_resident_count=len(active_residents),
        native_active_and_displaced_residents=len(active_residents & displaced),
        residents_with_purpose_changes=len(purpose_changes), purpose_change_count=sum(purpose_changes.values()),
        residents_with_animation_time_progress=len({resident for (resident, _), values in progress.items() if len(values) > 1}),
        project_counters=counters, safe_exit=safe, native_diagnostics=diagnostics,
        ready_native_resident_count=ready_native_count, functional_gates=functional_gates,
        all_functional_gates_passed=all(functional_gates.values()),
        constraints=dict(maximum_path_starts_per_project_tick=counters.get('maxPathStartsPerTick'),
                         motion_rejected=counters.get('motionRejected'), playback_rejected=counters.get('playbackRejected'),
                         bridge_errors=counters.get('bridgeErrors')),
        scope='Native state and project purpose evidence; visual image review and CPU/GPU timing are separate')
    if mode=='geometry':
        result['native_geometry']=native_geometry
        result['native_candidates']=candidate_results
        result['validation_scope']='authoring_queries_only'
        result['validation_passed']=bool(native_geometry and complete['data']['reason']=='geometry_queries_complete')
        result['scope']='Native authoring query completion, not acceptance of the published scene'
    elif mode.startswith('timing_'):
        result['validation_scope'] = 'native_stable_timing'
        result['warmup_activation_passed'] = (len(warmup_probes) == 2 and len(active_residents & displaced) > 0 and
            all(probe['active_count'] > 0 and probe['game_seconds'] < 30 and
                probe['resolved_to_viewpoint_meters'] is not None and probe['resolved_to_viewpoint_meters'] < 12
                for probe in warmup_probes))
        result['enabled_project_completion_passed'] = mode != 'timing_enabled' or counters.get('completed', 0) > 0
        result['validation_passed'] = (events['resident_change'] == events['snapshot'] == 0 and
            result['warmup_activation_passed'] and result['enabled_project_completion_passed'])
        result['scope'] = 'QA lifecycle and two pre30-second native motion probes. Native stable profiler report owns timing acceptance.'
    else:
        result['validation_scope'] = 'full_population_functional' if full_suite else 'targeted_native_visual'
        accepted_gates = result['all_functional_gates_passed'] if full_suite else result['all_targeted_gates_passed']
        result['validation_passed'] = (accepted_gates and
            native_geometry is not None and native_geometry['blockedCount']==0 and
            complete['data']['reason'] == 'requested_game_duration' and
            (mode != 'safe_exit' or all(safe.values())))
        if not full_suite:
            result['scope'] = ('Targeted native visual state evidence for ' + ', '.join(expected) +
                '; actual image review remains required. This run does not establish five-activity or timing acceptance.')
        result['native_geometry']=native_geometry
        result['native_static_corridors_clear']=native_geometry is not None and native_geometry['blockedCount']==0
    if require_dialogue:
        names={r['alias']for r in dialogue_bodies}
        result['dialogue_gates']={
            'all_jobs_returned_to_work':{'cashier','office','reception'}<={r['job']for r in dialogue_returns},
            'all_reactions_played':{'ReactNotice','ReactGreet','ReactAgree','ReactDecline','ReactFarewell'}<=names,
            'talk_and_listen_played':any(n.startswith('Talk')for n in names) and any(n.startswith('Listen')for n in names),
            'native_slots_progressed':bool(dialogue_bodies) and all(r['slot']['clipName']==r['alias'] and r['slot']['playbackTime']>.2 and r['slot']['weight']>0 for r in dialogue_bodies)}
        result['validation_passed']=result['validation_passed'] and all(result['dialogue_gates'].values())
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('telemetry', type=Path)
    parser.add_argument('--output', type=Path)
    parser.add_argument('--expected-activities', nargs='+', choices=SUPPORTED_ACTIVITIES, default=CROWD_ACTIVITIES)
    args = parser.parse_args()
    result = analyze(args.telemetry.resolve(strict=True), args.expected_activities)
    text = json.dumps(result, ensure_ascii=False, indent=2) + '\n'
    if args.output:
        path = args.output.resolve()
        evidence = Path('D:/WorkSpace/ForestEngine/EngineDoc/07_Evidence').resolve()
        assert evidence in path.parents, 'Runtime QA reports belong in canonical EngineDoc evidence'
        path.write_text(text, encoding='utf-8')
    print(text)


if __name__ == '__main__':
    main()
