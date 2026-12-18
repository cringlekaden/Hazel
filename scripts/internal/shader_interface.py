"""Normalize Slang target layouts and reflected SPIR-V against the same versioned contract."""
import re


def require(label, actual, expected):
    if actual != expected:
        raise ValueError(f'{label}: expected {expected}, emitted {actual}')


def metal_type(t):
    if t['kind'] == 'array':
        return metal_type(t['elementType'])
    if t['kind'] == 'resource':
        prefix = {'vec4':'', 'ivec4':'i', 'uvec4':'u'}[metal_type(t['resultType'])]
        return prefix + t['baseShape']
    if t['kind'] == 'samplerState':
        return 'sampler'
    if t['kind'] == 'scalar':
        return {'uint32':'uint', 'int32': 'int', 'float32': 'float'}[t['scalarType']]
    if t['kind'] == 'matrix':
        require('matrix dimensions', (t['rowCount'], t['columnCount'], metal_type(t['elementType'])), (4, 4, 'float'))
        return 'mat4'
    return {'uint':'uvec', 'int': 'ivec', 'float': 'vec'}[metal_type(t['elementType'])] + str(t['elementCount'])


def check_metal(spec, stage, info):
    label = stage['entry']
    require(label + ' entry count', len(info['entryPoints']), 1)
    entry = info['entryPoints'][0]
    require(label + ' stage', (entry['name'], entry['stage']), (label, stage['stage']))
    for side, arg in [('inputs', entry['parameters'][0]), ('outputs', entry.get('result', {'type':{'fields':[]}}))]:
        locations = [(f['binding']['index'], metal_type(f['type'])) for f in arg['type']['fields']
                     if f.get('semanticName') != 'SV_POSITION']
        require(label + ' ' + side, sorted(locations), list(enumerate(stage[side])))
    blocks = {p['name']: p for p in info['parameters']}
    for name, kind, _, index in stage.get('resources', []):
        arg = blocks.pop(name)
        require(name + ' type', metal_type(arg['type']), kind)
        space = 'samplerState' if kind == 'sampler' else 'shaderResource'
        require(name + ' binding', arg['binding'], dict(kind=space,index=index))
    if stage['stage'] == 'fragment':
        for name, index, _ in spec['specialization']:
            arg = blocks.pop(name)
            require(name + ' type', arg['type']['scalarType'], 'bool')
            require(name + ' index', arg['binding'], dict(kind='specializationConstant',index=index))
    require(label + ' bindings', sorted(blocks), sorted(stage['records'] + stage['tables']))
    for name, p in blocks.items():
        table = name in stage['tables']
        block = spec['tables' if table else 'records'][name]
        prefix = f'{label} {name} '
        require(prefix + 'access', p['type'].get('access', 'read'), block['access'])
        if block['kind'] == 'structured':
            require(prefix + 'shape', p['type']['baseShape'], 'structuredBuffer')
            require(prefix + 'bindings', p['bindings'], [dict(kind='constantBuffer', index=block['binding']),
                                                        dict(kind='shaderResource', index=0, count=0)])
            record = p['type']['resultType']
        else:
            require(prefix + 'type', p['type']['kind'], 'parameterBlock' if table else 'constantBuffer')
            require(prefix + 'binding', p['binding'], {'kind':'constantBuffer', 'index':block['metalBuffer' if table else 'binding']})
            record = p['type']['elementType']
        require(prefix + 'layout', record['sizes'], [dict(kind='uniform', value=block['size'], alignment=block['alignment'])])
        members = []
        for field in record['fields']:
            t, binding = field['type'], field['binding']
            member = [field['name'], metal_type(t), binding['offset']]
            if t['kind'] == 'array':
                member.extend([t['elementCount'], binding['elementStride']])
            members.append(member)
        require(prefix + 'members/offsets/counts/strides', members, block['members'])


def check_spirv(spec, stage, info, assembly):
    label = stage['entry']
    target = spec['targets']['spirv']
    for op, key in [('Capability', 'capabilities'), ('Extension', 'extensions')]:
        require(label + ' ' + key, sorted(re.findall(r'Op' + op + r' "?([^"\s]+)', assembly)), sorted(target[key]+stage.get('spirvCapabilities' if op == 'Capability' else 'spirvExtensions', [])))
    require(label + ' interface groups', set(info) - {'types','inputs','outputs','entryPoints','ubos','ssbos',
                                                    'separate_images','separate_samplers','specialization_constants'}, set())
    constants = sorted([c['name'], c['id'], c['default_value']] for c in info.get('specialization_constants', [])
                       if c['type'] == 'bool')
    require(label + ' constants', constants, sorted(spec['specialization']) if stage['stage']=='fragment' else [])
    require(label + ' bool count', len(constants), len(info.get('specialization_constants', [])))
    require(label + ' entry', info['entryPoints'], [dict(name=stage['spirvEntry'], mode=stage['stage'][:4])])
    for side in ('inputs', 'outputs'):
        locations = [(f['location'], f['type']) for f in info.get(side, [])]
        expected = [(i, t) for i, t in enumerate(stage[side])
                    if side != 'inputs' or i not in stage.get('spirvInactive', [])]
        require(label + ' ' + side, sorted(locations), expected)
    expected = {}
    for name in stage['records']:
        r = spec['records'][name]
        expected[r['set'], r['binding'], r['kind']] = r
    blocks = [(p, kind) for group, kind in [('ubos','uniform'),('ssbos','structured')] for p in info.get(group, [])]
    require(label + ' buffer bindings', sorted((p['set'],p['binding'],k) for p,k in blocks), sorted(expected))
    for p, kind in blocks:
        block = expected[p['set'], p['binding'], kind]
        prefix = f"{label} set {p['set']} binding {p['binding']} "
        fields = info['types'][p['type']]['members']
        if kind == 'structured':
            rows, = fields
            require(prefix + 'storage', (p.get('readonly'), rows['offset'], rows['array']), (True,0,[0]))
            require(prefix + 'block size', rows['array_stride'], block['size'])
            fields = info['types'][rows['type']]['members']
        else:
            require(prefix + 'block size', p['block_size'], block['size'])
        members = []
        for field in fields:
            t = field
            if field['type'] in info['types']:
                # Slang wraps a std140 array in a one-member struct.
                t, = info['types'][field['type']]['members']
                require(prefix + 'array base', t['offset'], 0)
            member = [field['name'], t['type'], field['offset']]
            if 'array' in t:
                member.extend([*t['array'], t['array_stride']])
            if t['type'] == 'mat4':
                require(prefix + 'matrix', (t.get('row_major', False), t['matrix_stride']),
                        (spec['matrix']['spirv']=='RowMajor', spec['matrix']['stride']))
            members.append(member)
        require(prefix + 'members/offsets/counts/strides', members, block['members'])
    actual = [(r['set'],r['binding'],r['type'],r.get('array')) for group in ('separate_images','separate_samplers')
              for r in info.get(group, [])]
    wanted = [(space, index, kind, None) for _, kind, space, index in stage.get('resources', [])]
    for name in stage['tables']:
        t = spec['tables'][name]
        for binding, member in zip(t['bindings'], t['members']):
            wanted.append((t['set'], binding, member[1], [member[3]]))
    require(label + ' resource set/binding/type/capacity', sorted(actual), sorted(wanted))


def check_structured(name, block, metal, spirv):
    """Compare structured element layout across the two targets, including different alignments."""
    prefix = name + ' structured buffer '
    arg, = (p for p in metal['parameters'] if p['name'] == name)
    require(prefix + 'Metal binding', arg['binding'], dict(kind='constantBuffer', index=block['metalBuffer']))
    require(prefix + 'Metal shape', arg['type']['baseShape'], 'structuredBuffer')
    require(prefix + 'Metal access', arg['type'].get('access', 'read'), block['access'])
    element = arg['type']['resultType']
    require(prefix + 'Metal layout', element['sizes'],
            [dict(kind='uniform', value=block['stride'], alignment=block['metalAlignment'])])
    require(prefix + 'Metal fields', [[f['name'], metal_type(f['type']), f['binding']['offset']]
                                      for f in element['fields']], block['members'])
    resources = [r for r in spirv['ssbos'] if (r['set'], r['binding']) == (block['set'], block['binding'])]
    require(prefix + 'SPIR-V set/binding count', len(resources), 1)
    resource = resources[0]
    require(prefix + 'SPIR-V access', 'read' if resource.get('readonly') else 'readWrite', block['access'])
    rows, = spirv['types'][resource['type']]['members']
    require(prefix + 'SPIR-V offset/stride', (rows['offset'], rows['array_stride']), (0, block['stride']))
    require(prefix + 'SPIR-V fields', [[f['name'], f['type'], f['offset']]
                                       for f in spirv['types'][rows['type']]['members']], block['members'])
