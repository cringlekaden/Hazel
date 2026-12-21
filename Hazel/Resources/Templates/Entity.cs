using Hazel;

namespace @NAMESPACE@ {
    public class @CLASS@ : Entity {
        public Prefab SpawnAsset;
        private Entity spawned;
        void OnCreate() { }
        void OnUpdate(float dt) {
            // After Build Scripts, assign this class in Properties > Script.
            // Create an explicit override for SpawnAsset and choose a prefab.
            if (Input.IsKeyDown(KeyCode.Space) && spawned == null && SpawnAsset != null && SpawnAsset.IsAssigned)
                spawned = Entity.Instantiate(SpawnAsset, Translation);
            if (Input.IsKeyDown(KeyCode.R) && spawned != null) { spawned.Destroy(); spawned = null; }
        }
        void OnDestroy() { if (spawned != null) spawned.Destroy(); }
    }
}
