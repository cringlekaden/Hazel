"""Generate the T5b square torus. Exact corner welds close both annular rims."""
from pathlib import Path
import sys
from hollow import Model, vessel

model = Model()
ring = vessel(model, "Ring", 4, [(.4, -.5), (.5, -.5), (.5, .5), (.4, .5), (.4, -.5)])
model.doc.update(meshes=[ring], nodes=[dict(mesh=0)], scenes=[dict(nodes=[0])], scene=0,
                 materials=[dict(name="Glass", pbrMetallicRoughness=dict(metallicFactor=0, roughnessFactor=0),
                                 extensions=dict(KHR_materials_transmission=dict(transmissionFactor=1),
                                                 KHR_materials_volume=dict(thicknessFactor=.1)))],
                 extensionsUsed=["KHR_materials_transmission", "KHR_materials_volume"])
Path(sys.argv[1]).write_bytes(model.bytes())
