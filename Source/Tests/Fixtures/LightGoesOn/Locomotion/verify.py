"""python verify.py <30 Hz data.csv> [<60 + 120 Hz data.csv>]"""
import sys
import numpy as np
import pandas as pd


def check_frames(data):
    assert data.stage.iloc[-1] == 'finished'
    assert (data.frame == data.camid).all()
    assert (data.vcalc - data.v).abs().max() < 0.001


def validate(data, suffix):
    def stage(key):
        rows = data[data.stage == key + suffix]
        assert len(rows), key
        assert (rows.dt - 1/int(suffix or 30)).abs().max() < 1e-6
        return rows

    stops = {'jogstop': 'JogEnd', 'tapstop': 'Idle'}
    # Skipping GPU submission must not silently freeze the pose at the bind frame.
    run = stage('jog')
    assert np.ptp(run.hip_y) > .01 and np.ptp(run.left_y) > .03, 'Jog pose did not advance'
    if suffix:
        stops.update(dashstop='DashEnd', wallstop='Idle')
        # 以 -99° 斜撞 X 法线的墙。只约束法向穿入，沿 Z 的切向滑动必须保留。
        wall = stage('wall')
        contact = wall[wall.st > 1]
        assert wall.v.max() > 2.9 and contact.velocity_x.abs().max() < .01
        assert contact.center_x.min() > 37.29 and contact.velocity_z.iloc[-1] < -.1
    else:
        stops.update(altup='WalkEnd', keepalt='WalkEnd', stopwalklead='WalkEnd',
                     shiftup='DashEnd', holdshift='DashEnd', stopdashlead='DashEnd')
        assert stage('jump').ground.min() == 0 and stage('land').ground.iloc[-1] == 1
        for key in ('rampwalk', 'rampjog'):
            ramp = stage(key)
            assert ramp.bottom.iloc[0] - ramp.bottom.iloc[-1] > .5
            assert not ramp.air.any() and ramp.ground.iloc[-1] == 1
        assert stage('recover').v.iloc[-1] > 2.9
        assert stage('right').yaw.iloc[4] > -175
    for key, expected in stops.items():
        rows = stage(key)
        assert rows.base.iloc[0] == expected, key
        assert rows.v.iloc[-1] < .1 and rows.base.iloc[-1] == 'Idle', key
        assert rows.ground.all() and (rows.bottom - rows.bottom.iloc[0]).abs().max() < .005, key
    for key in ('jog','jogstop','dash' if suffix else 'shift','dashstop' if suffix else 'holdshift','reverse'):
        rows = stage(key)
        assert rows.ground.all() and (rows.gap - .0215).abs().max() < .005, key
    turn = stage('reverse')
    assert turn.v.min() < .1 and turn.v.iloc[-1] > 2.9
    active = turn[turn.v > .1]
    angle = np.rad2deg(np.arctan2(active.velocity_x,active.velocity_z))
    error = ((angle - active.yaw + 180) % 360 - 180).abs().max()
    assert error < 50, error
    for key in ('jogstop','dashstop' if suffix else 'holdshift'):
        stop = stage(key)
        elapsed = stop[stop.v < .1].st.iloc[0]
        distance = (stop.v * stop.dt).sum()
        assert .2 < elapsed < .6 and .2 < distance < 1.05
        print(f'{key}{suffix} stopped at {elapsed:.3f}s, {distance:.3f}m')
    print(f'PASS {suffix or 30} Hz, maximum moving pivot error {error:.2f} deg')


if __name__ == '__main__':
    main = pd.read_csv(sys.argv[1])
    check_frames(main)
    validate(main, '')
    if len(sys.argv) > 2:
        rates = pd.read_csv(sys.argv[2])
        check_frames(rates)
        for hz in ('60','120'):
            validate(rates, hz)
