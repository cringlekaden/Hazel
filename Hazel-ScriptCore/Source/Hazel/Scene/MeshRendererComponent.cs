namespace Hazel {
    public class MeshRendererComponent : Component {
        /// <summary>Override the reach target and pole point in this rig's model space.</summary>
        public bool SetModelReach(Vector3 target, Vector3 pole) =>
            InternalCalls.MeshRendererComponent_SetModelReach(Entity.CheckedID, ref target, ref pole, false);
        public bool ClearModelReach()
        {
            Vector3 target = Vector3.Zero, pole = Vector3.Zero;
            return InternalCalls.MeshRendererComponent_SetModelReach(Entity.CheckedID, ref target, ref pole, true);
        }
        private enum ParameterType { Boolean, Float, Integer, Trigger }
        public bool SetAnimationBool(string name, bool value) =>
            InternalCalls.MeshRendererComponent_SetAnimationParameter(Entity.CheckedID, name, (int)ParameterType.Boolean, value ? 1 : 0);
        public bool SetAnimationInteger(string name, int value) =>
            InternalCalls.MeshRendererComponent_SetAnimationParameter(Entity.CheckedID, name, (int)ParameterType.Integer, value);
        public bool SetAnimationTrigger(string name) =>
            InternalCalls.MeshRendererComponent_SetAnimationParameter(Entity.CheckedID, name, (int)ParameterType.Trigger, 1);
        /// <summary>Sets a named Float parameter on this mesh's running skeletal graph.</summary>
        /// <returns>True when the graph accepts the parameter and value.</returns>
        public bool SetAnimationFloat(string name, float value) {
            return InternalCalls.MeshRendererComponent_SetAnimationFloat(Entity.CheckedID, name, value);
        }
    }
}
