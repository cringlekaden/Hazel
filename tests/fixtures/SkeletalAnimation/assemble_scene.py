"""Assemble a native test scene from two accepted skeletal import prefabs."""
import re
import sys
from pathlib import Path

project = Path(sys.argv[1])
assets = project / 'Assets'
gallery = (assets / 'Gallery.hazel').read_text()
scene = gallery[:gallery.index('- Entity: 3')].replace('Authored Texture Compression', 'Skeletal Animation M1')
scene = scene.replace('    - 10\n    Rotation:', '    - 14\n    Rotation:', 1)
scene = scene.replace('  Exposure: 0', '  Exposure: 0\n  TemporalAA: true')
for index, (label, x, y) in enumerate((('Analytic', -3, 0), ('Analytic', 1, 0), ('RiggedSimple', -1, -2.5))):
    entities = (assets / 'Characters' / label / 'Model.hprefab').read_text().split('Entities:\n', 1)[1]
    ids = re.findall(r' Entity: ([0-9]+)', entities)
    for ordinal, uuid in enumerate(ids):
        entities = re.sub(rf'(?<=: ){uuid}(?=\n)', str(100 + index * 100 + ordinal), entities)
    entities = entities.replace('Order: 0\n', f'Order: {2+index}\n', 1)
    scale = .4 if label == 'RiggedSimple' else 1
    entities = entities.replace('Translation: [0, 0, 0]', f'Translation: [{x}, {y}, 0]', 1)
    entities = entities.replace('Scale: [1, 1, 1]', f'Scale: [{scale}, {scale}, {scale}]', 1)
    entities = "\n".join(line[2:] for line in entities.splitlines())
    scene += entities + '\n'
(assets / 'Animation.hazel').write_text(scene)
descriptor = project / 'Animation.hproj'
descriptor.write_text((project / 'TextureCompression.hproj').read_text().replace('Gallery.hazel', 'Animation.hazel'))
