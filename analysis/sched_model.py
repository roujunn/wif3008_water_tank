"""
Fixed-priority preemptive scheduling model of the WIF3008 water-tank task set.
Used ONLY to check the hand-calculated Part 1.4 prediction (not a measurement).

Model rules (match sketch.ino):
  - single core, higher number = higher priority, preemption at any instant
  - periodic tasks use vTaskDelayUntil: releases at k*T from a common t=0
    (synchronous release = critical instant), an overrun job delays the next one
  - Link: xQueueReceive (half of C_link), vTaskDelay(10 ticks) -> wakes on the
    10th tick boundary after the call (ticks at integer ms), then forward
    (other half of C_link) -> PumpCtrl preempts at once (P5)
  - Telemetry sends STATUS at the end of its job
  - Sensor reads the scripted level at job start, sends PUMP_OFF / PUMP_ON at job end
  - scripted level: 2000 at sample 0, +50 per sample if pump ON, -50 if OFF
  - context-switch / tick-ISR overhead ignored (folded into C)
"""
import math, sys, json

EPS = 1e-9

def run(C, T_end, sensor_C=None, verbose=False):
    Cs = C['Sensor'] if sensor_C is None else sensor_C
    per = {'Sensor': (3, 20.0, Cs), 'Telemetry': (2, 100.0, C['Telemetry']),
           'Analytics': (1, 200.0, C['Analytics'])}
    st = {n: {'next_rel': 0.0, 'pending': [], 'cur': None} for n in per}
    jobs = {n: [] for n in per}          # dicts: id, release, start, finish
    link = {'state': 'wait', 'rem': 0.0, 'wake': None, 'msg': None}
    linkq, pumpq = [], []
    pump = {'rem': 0.0, 'msg': None}
    msgs = []                            # dicts: id, kind, event, sample, tx_start, finish
    segs = []                            # (task, start, end)
    level, pump_on_gpio, sensor_flag = 2000, True, True
    sample_no = 0
    next_id = 1
    t = 0.0

    def send(kind, sample_rel):
        nonlocal next_id
        m = {'id': next_id, 'kind': kind, 'event': t, 'sample': sample_rel,
             'tx_start': None, 'finish': None}
        next_id += 1
        msgs.append(m); linkq.append(m)
        if link['state'] == 'wait':
            link['state'] = 'rx'; link['rem'] = C['Link'] / 2

    while t < T_end - EPS:
        # releases due now
        for n, (p, T, c) in per.items():
            s = st[n]
            while s['next_rel'] <= t + EPS:
                s['pending'].append(s['next_rel']); s['next_rel'] += T
        # link wake
        if link['state'] == 'blocked' and link['wake'] <= t + EPS:
            link['state'] = 'fwd'; link['rem'] = C['Link'] / 2
        # start periodic jobs if idle
        for n, (p, T, c) in per.items():
            s = st[n]
            if s['cur'] is None and s['pending']:
                rel = s['pending'].pop(0)
                s['cur'] = {'id': len(jobs[n]), 'release': rel, 'start': None,
                            'finish': None, 'rem': c}
                jobs[n].append(s['cur'])
        # ready set
        ready = []
        if pump['msg'] is None and pumpq:
            pump['msg'] = pumpq.pop(0); pump['rem'] = C['PumpCtrl']
        if pump['msg'] is not None: ready.append((5, 'PumpCtrl'))
        if link['state'] in ('rx', 'fwd'): ready.append((4, 'Link'))
        for n, (p, T, c) in per.items():
            if st[n]['cur'] is not None: ready.append((p, n))
        # next external event
        nxt = min(st[n]['next_rel'] for n in per)
        if link['state'] == 'blocked': nxt = min(nxt, link['wake'])
        nxt = min(nxt, T_end)
        if not ready:
            segs.append(('Idle', t, nxt)); t = nxt; continue
        ready.sort(reverse=True)
        who = ready[0][1]
        if who == 'PumpCtrl': rem = pump['rem']
        elif who == 'Link': rem = link['rem']
        else:
            job = st[who]['cur']; rem = job['rem']
            if job['start'] is None:
                job['start'] = t
                if who == 'Sensor':   # analogRead at job start: scripted level
                    if sample_no > 0:
                        level += 50 if pump_on_gpio else -50
                    job['level'] = level; sample_no += 1
        dt = min(rem, nxt - t)
        if segs and segs[-1][0] == who and abs(segs[-1][2] - t) < EPS:
            segs[-1] = (who, segs[-1][1], t + dt)
        else:
            segs.append((who, t, t + dt))
        t += dt
        if who == 'PumpCtrl':
            pump['rem'] -= dt
            if pump['rem'] <= EPS:
                m = pump['msg']; m['finish'] = t
                if m['kind'] == 'PUMP_OFF': pump_on_gpio = False
                elif m['kind'] == 'PUMP_ON': pump_on_gpio = True
                pump['msg'] = None
        elif who == 'Link':
            link['rem'] -= dt
            if link['rem'] <= EPS:
                if link['state'] == 'rx':
                    m = linkq.pop(0); m['tx_start'] = t; link['msg'] = m
                    tick = math.floor(t + EPS)
                    link['state'] = 'blocked'; link['wake'] = tick + 10.0
                else:  # fwd done -> to pump queue
                    pumpq.append(link['msg']); link['msg'] = None
                    if linkq: link['state'] = 'rx'; link['rem'] = C['Link'] / 2
                    else: link['state'] = 'wait'
        else:
            job = st[who]['cur']; job['rem'] -= dt
            if job['rem'] <= EPS:
                job['finish'] = t
                if who == 'Telemetry':
                    send('STATUS', None)
                elif who == 'Sensor':
                    if sensor_flag and job['level'] >= 3700:
                        send('PUMP_OFF', job['release']); sensor_flag = False
                    elif (not sensor_flag) and job['level'] <= 2000:
                        send('PUMP_ON', job['release']); sensor_flag = True
                st[who]['cur'] = None
    return jobs, msgs, segs

def summary(jobs, msgs, deadlines, T_end):
    out = {}
    for n, js in jobs.items():
        D = deadlines[n]
        rel = [j for j in js if j['release'] + D <= T_end]   # outcome decidable
        done = [j for j in rel if j['finish'] is not None]
        miss = [j for j in rel if j['finish'] is None or j['finish'] - j['release'] > D + 1e-6]
        out[n] = {'released_decidable': len(rel), 'completed': len(done),
                  'max_R': round(max((j['finish'] - j['release'] for j in done), default=0), 3),
                  'misses': len(miss)}
    off = [m for m in msgs if m['kind'] == 'PUMP_OFF' and m['finish'] is not None]
    out['PumpOff'] = {'count': len(off),
                      'max_from_sample': round(max((m['finish'] - m['sample'] for m in off), default=0), 3),
                      'min_from_sample': round(min((m['finish'] - m['sample'] for m in off), default=0), 3),
                      'max_from_event': round(max((m['finish'] - m['event'] for m in off), default=0), 3)}
    st_ = [m for m in msgs if m['kind'] == 'STATUS' and m['finish'] is not None]
    out['STATUS'] = {'count': len(st_), 'max_e2e': round(max((m['finish'] - m['event'] for m in st_), default=0), 3)}
    return out

if __name__ == '__main__':
    C_est = {'PumpCtrl': 0.2, 'Link': 0.1, 'Sensor': 1.0, 'Telemetry': 2.0, 'Analytics': 30.0}
    C_avg = {'PumpCtrl': 0.019, 'Link': 0.049, 'Sensor': 1.137, 'Telemetry': 2.145, 'Analytics': 29.994}
    C_max = {'PumpCtrl': 0.020, 'Link': 0.082, 'Sensor': 1.516, 'Telemetry': 2.174, 'Analytics': 29.995}
    D = {'Sensor': 20, 'Telemetry': 100, 'Analytics': 200}
    res = {}
    for name, C in [('est', C_est), ('avg', C_avg), ('max', C_max)]:
        for mode, sc in [('normal', None), ('stress', C[ 'Sensor'] - (1.0 if name=='est' else 1.0) + 17.0)]:
            jobs, msgs, segs = run(C, 30000.0, sensor_C=sc)
            a0 = jobs['Analytics'][0]
            res[f'{name}-{mode}'] = {
                'sensor_C': sc if sc else C['Sensor'],
                'A0_finish': round(a0['finish'], 3) if a0['finish'] else None,
                'summary': summary(jobs, msgs, D, 30000.0)}
            if mode == 'normal' or name == 'est':
                first = [(s[0], round(s[1], 3), round(s[2], 3)) for s in segs if s[1] < 40]
                res[f'{name}-{mode}']['segments_0_40'] = first
    json.dump(res, sys.stdout, indent=1)
