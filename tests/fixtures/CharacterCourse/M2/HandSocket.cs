using System;
using Hazel;

namespace CharacterCourse
{
    public class HandSocket : Entity
    {
        private bool observed;

        void OnUpdate(float dt)
        {
            Vector3 position;
            if (observed || !TryGetJointAttachmentPosition(out position)) return;
            if (float.IsNaN(position.X) || float.IsNaN(position.Y) || float.IsNaN(position.Z))
                throw new InvalidOperationException("Invalid presented hand position");
            Console.WriteLine("Managed hand socket resolved");
            observed = true;
        }
    }
}
