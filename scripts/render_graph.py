"""Read Hazel HZG1 lines from a combined application log. No GPU or project needed."""
import argparse
import collections
import json
import sys

OPS = 'graphics compute transfer readback external build refit trace as-properties'.split()
HAZARDS = 'RAW WAR WAW explicit'.split()
ORIGINS = 'produced host queue missing'.split()
PLAN = 'serial recording role width height waits passes resources edges exports'
RESOURCE = ('id backing kind scope slot generation content variant origin writer initialized extent '
            'layers aspect format samples width height bytes first last')
REGION = 'plane first count layer layers'
USE = 'pass resource access stage usage load store resolve ' + REGION
EDGE = 'source target resource hazard srcStage dstStage ' + REGION
INVALID = 2**32 - 1
KINDS = 'buffer image view sampler acceleration'.split()
STAGES = 'transfer compute vertex fragment attachment external acceleration'.split()
LOADS = 'none load clear discard'.split()
STORES = 'none store discard resolve store-resolve'.split()
VERSION = 'kind scope slot generation content variant'.split()


def wire_size(line):
    return len(line.rstrip('\r\n').encode('utf-8')) + 1


def save_once(table, key, row):
    if key in table:
        raise ValueError(f'Duplicate record {key}')
    table[key] = row


def fields(spec, data):
    names = spec.split()
    if len(data) != len(names):
        raise ValueError(f'Expected {spec}, found {data}')
    row = {k: v if k in ('role', 'route', 'name') else int(v) for k, v in zip(names, data)}
    if any(isinstance(v, int) and v < 0 for v in row.values()):
        raise ValueError('Negative unsigned field')
    return row


def read(lines):
    sessions = {}
    for line in lines:
        if not line.startswith('HZG1 '):
            continue
        _, device, tag, *data = line.split()
        session = sessions.setdefault(device, dict(plans={}, commits={}, complete={}, ui=[], entries=[], events=[]))
        if tag == 'dropped':
            raise ValueError('Incomplete diagnostic capture')
        if tag == 'commit':
            record = fields('serial recording route barriers', data)
            save_once(session['commits'], record['serial'], record)
            session['events'].append(['commit', record['serial']])
        elif tag == 'complete':
            record = fields('serial event valid', data)
            save_once(session['complete'], record['serial'], record)
            session['events'].append(['complete', record['serial']])
        elif tag == 'ui':
            session['ui'].append(fields('recording host backing', data))
        else:
            packet = int(data.pop(0))
            if packet < 1:
                raise ValueError('Invalid packet ID')
            if tag == 'plan':
                if packet in session['plans']:
                    raise ValueError('Duplicate packet. Read one process log at a time.')
                session['plans'][packet] = dict(header=fields(PLAN, data), wire=wire_size(line),
                                                 passes=[], resources=[],
                                                 uses=[], edges=[], exports=[], references=[])
                continue
            plan = session['plans'][packet]
            if tag not in ('encode', 'cost'):
                plan['wire'] += wire_size(line)
            if tag == 'encode':
                if int(data[0]) != plan['header']['recording']:
                    raise ValueError('Wrong recording')
                session['entries'].append(packet)
            elif tag == 'cost':
                save_once(plan, 'cost', fields('microseconds bytes', data))
            elif tag == 'pass':
                plan['passes'].append(fields('id op observable uses name', data[:4] + [' '.join(data[4:])]))
            else:
                key, spec = {'resource': ('resources', RESOURCE), 'use': ('uses', USE),
                             'edge': ('edges', EDGE), 'export': ('exports', 'resource ' + REGION),
                             'reference': ('references', 'resource input')}[tag]
                if tag == 'reference' and len(data) > 2:
                    spec += ' ' + REGION
                plan[key].append(fields(spec, data))
    if not sessions:
        raise ValueError('No HZG1 data. Set HAZEL_GRAPH_INSPECT to a positive submission serial.')
    return sessions


def analyze(plan):
    head = plan['header']
    if 'cost' not in plan or any(len(plan[k]) != head[k] for k in ('passes','resources','edges','exports')):
        raise ValueError('Truncated plan')
    if plan['cost']['bytes'] != plan['wire']:
        raise ValueError('Incomplete plan payload')
    resources, passes = plan['resources'], plan['passes']
    for ref in plan['references']:
        if max(ref['resource'], ref['input']) >= len(resources):
            raise ValueError('Invalid indirect reference')
    for i, item in enumerate(resources):
        if item['id'] != i:
            raise ValueError('Broken resource index')
        item.update(producer=None, consumer=None, exported=False, ready=ORIGINS[item['origin']],
                    type=KINDS[item['kind']], external=False, lastUse=None, readers=[], writers=[])
    roots = set()
    parents = collections.defaultdict(set)
    for edge in plan['edges']:
        if not 0 <= edge['source'] < edge['target'] < len(passes):
            raise ValueError('Dependency outside supplied order')
        edge['reason'] = HAZARDS[edge['hazard']]
        if edge['resource'] != INVALID and edge['resource'] >= len(resources):
            raise ValueError('Missing edge resource')
        if (edge['resource'] == INVALID) != (edge['reason'] == 'explicit'):
            raise ValueError('Invalid order dependency')
        parents[edge['target']].add(edge['source'])
    for out in plan['exports']:
        resources[out['resource']]['exported'] = True
    for use in plan['uses']:
        i = use['pass']
        item = resources[use['resource']]
        if i >= len(passes) or use['access'] > 2 or not item['first'] <= i <= item['last']:
            raise ValueError('Use outside lifetime')
        use.update(begin=LOADS[use['load']], end=STORES[use['store']], pipeline=STAGES[use['stage']])
        item['lastUse'] = i
        item['external'] |= OPS[passes[i]['op']] == 'external'
        if use['access'] != 1 or use['load'] == 1:
            item['readers'].append(i)
            item['consumer'] = i
        if use['access'] != 0:
            item['writers'].append(i)
            if item['producer'] is None:
                item['producer'] = i
            if item['exported'] or item['origin'] != 0:
                roots.add(i)
        if use['resolve'] != INVALID:
            # Graph::Compile applies an implicit write at the same pass.
            resolved = resources[use['resolve']]
            resolved['lastUse'] = i
            resolved['writers'].append(i)
            if resolved['producer'] is None:
                resolved['producer'] = i
            if resolved['exported'] or resolved['origin'] != 0:
                roots.add(i)
    counts = collections.Counter(u['pass'] for u in plan['uses'])
    for i, op in enumerate(passes):
        if op['id'] != i or counts[i] != op['uses']:
            raise ValueError('Missing operation or binding')
        op['operation'] = OPS[op['op']]
        if op['observable'] or OPS[op['op']] in ('external','readback'):
            roots.add(i)
    live = set(roots)
    peak = peak_bytes = 0
    for i in reversed(range(len(passes))):
        if i in live:
            live.update(parents[i])
        active = {r['backing']: r['bytes'] for r in resources if r['first'] <= i <= r['last']}
        peak = max(peak, len(active))
        peak_bytes = max(peak_bytes, sum(active.values()))
    plan['analysis'] = dict(roots=sorted(roots), unrooted=sorted(set(range(len(passes))) - live),
                            adjacentWithoutEdge=[[i-1,i] for i in range(1,len(passes)) if i-1 not in parents[i]],
                            peakBackings=peak, peakBytes=peak_bytes)


def summarize(session):
    # Supplied positions are local to a packet. Encoder entry is nested and
    # does not impose a linear order between the passes of different packets.
    groups = {}
    active = set()
    peak = 0
    for event, serial in session['events']:
        if event == 'commit':
            active.add(serial)
            peak = max(peak, len(active))
        else:
            active.discard(serial)
    session['peakObservedInFlight'] = peak
    writers = {}

    def version(item):
        return tuple(item[k] for k in VERSION)

    for packet, plan in session['plans'].items():
        analyze(plan)
        head = plan['header']
        serial = head['serial']
        submitted = session['commits'].get(serial, {}).get('recording') == head['recording']
        if packet not in session['entries']:
            plan['state'] = 'compiled only'
            continue
        if not submitted:
            plan['state'] = 'entered without observed commit'
            continue
        end = session['complete'].get(serial)
        plan['state'] = 'submitted' if not end else 'completed' if end['valid'] else 'invalid'
        for r in plan['resources']:
            key = r['backing']
            group = groups.setdefault(key, dict(bytes=0, uses=[], imported=False, exported=False,
                                                external=False, ui=[]))
            group['bytes'] = max(group['bytes'], r['bytes'])
            group['uses'].append([serial,packet,r['id']])
            group['imported'] |= r['origin'] != 0
            group['exported'] |= r['exported']
            group['external'] |= r['external']
            if r['producer'] is not None:
                writers.setdefault((serial, key, version(r)), []).append([packet, r['id']])
    committed = {item['recording']: serial for serial, item in session['commits'].items()}
    for ui in session['ui']:
        if ui['recording'] in committed and ui['backing'] in groups:
            groups[ui['backing']]['ui'].append(ui)
    category = collections.Counter()
    for group in groups.values():
        serials = {s for s, _, _ in group['uses']}
        group['uiSerials'] = sorted({committed[u['recording']] for u in group['ui']})
        group['serials'] = sorted(serials.union(group['uiSerials']))
        repeated = len(group['serials']) > 1
        group['class'] = ('multiRecording' if repeated else 'export' if group['exported'] or group['ui']
                          else 'external' if group['external'] else 'import' if group['imported'] else 'local')
        category[group['class']] += group['bytes']
        group['lastUIRecording'] = max((u['recording'] for u in group['ui']), default=None)
    for plan in session['plans'].values():
        local = []
        if plan['state'] not in ('completed', 'submitted'):
            continue
        for r in plan['resources']:
            group = groups.get(r['backing'])
            # Match a queue receipt, logical version and backing. A repeated
            # physical ordinal alone may instead record pool or address reuse.
            if r['writer']:
                r['observedWriters'] = writers.get((r['writer'], r['backing'], version(r)), [])
            if (group and group['class'] == 'local' and len(group['uses']) == 1
                    and r['producer'] is not None and r['bytes'] and r['kind'] == 1):
                local.append(r)
        # Identical visible dimensions are only a first filter. No usage,
        # storage mode, heap alignment or command-buffer proof is inferred.
        keys = 'format width height samples extent layers aspect bytes'.split()
        plan['analysis']['disjointLocalImages'] = [
            [a['id'], b['id']] for a in local for b in local
            if a['last'] < b['first'] and all(a[k] == b[k] for k in keys)]
    session.update(backings=groups, estimatedBytes=dict(category))


def report(session, match):
    groups = session['backings']
    print(f"{len(groups)} observed graph backings, byte estimates {session['estimatedBytes']}")
    if not session['plans']:
        print('No plans observed')
    print('Encoder entry order (nested)', *session['entries'])
    print('Peak observed submissions in flight', session['peakObservedInFlight'])
    for packet, plan in session['plans'].items():
        h, a = plan['header'], plan['analysis']
        if match and not any(match in op['name'].lower() for op in plan['passes']):
            continue
        print(f"  serial {h['serial']} recording {h['recording']} packet {packet} {h['role']} "
              f"{h['width']}x{h['height']} {plan['state']}, {h['edges']} edges, "
              f"peak {a['peakBytes']} B, unrooted {a['unrooted']}")
        for op in plan['passes']:
            i = op['id']
            if match and match not in op['name'].lower():
                continue
            edges = [f"{e['source']}->{e['target']} {e['reason']}" +
                     (f" r{e['resource']}" if e['resource'] != INVALID else '')
                     for e in plan['edges'] if i in (e['source'], e['target'])]
            print(f"    {i} {OPS[op['op']]} {op['name']}  " + ', '.join(edges))
            if not match:
                continue
            for u in plan['uses']:
                if u['pass'] != i:
                    continue
                r = plan['resources'][u['resource']]
                print(f"      {['R','W','RW'][u['access']]} r{r['id']} backing {r['backing']} "
                      f"{ORIGINS[r['origin']]} {r['width']}x{r['height']} range {u['first']}+{u['count']} "
                      f"layers {u['layer']}+{u['layers']} life {r['first']}..{r['last']} "
                      f"producer {r['producer']} last reader {r['consumer']} export {r['exported']} "
                      f"{u['pipeline']} {u['begin']}/{u['end']} writer serial {r['writer']}")
                if u['resolve'] != INVALID:
                    print(f"      W resolve r{u['resolve']}")


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('log', help='application log or - for standard input')
    cli.add_argument('--pass-name', default='', help='show bindings of matching passes')
    cli.add_argument('--json', action='store_true', help='emit all records and analysis')
    args = cli.parse_args()
    try:
        if args.log == '-':
            sessions = read(sys.stdin)
        else:
            with open(args.log, encoding='utf-8', errors='replace') as stream:
                sessions = read(stream)
        for device, session in sessions.items():
            summarize(session)
            if not args.json:
                print('Device session', device)
                report(session, args.pass_name.lower())
    except (ValueError, IndexError, KeyError, OSError) as error:
        cli.error(f'Cannot decode graph capture ({error})')
    if args.json:
        json.dump(sessions, sys.stdout)
        print()


if __name__ == '__main__':
    main()
