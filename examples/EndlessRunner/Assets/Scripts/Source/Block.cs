using System;
using Hazel;

namespace EndlessRunner;

// Each authored block holds scenery, one row of three obstacle groups and a coin trail.
// Only the block root moves each frame. Reuse the children on the next lap.
internal sealed class Block
{
    readonly Entity root, trail;
    readonly Entity[][] lanes = new Entity[3][];
    readonly Entity[] coins;
    static readonly float[] Arc = { .55f, .81f, 1.42f, 1.7f, .9f };
    int collected;
    string row;
    float z, trailX;

    public Block(Entity block, Entity obstacles, Entity path)
    {
        root = block;
        trail = path;
        coins = trail.Children;
        var groups = obstacles.Children;
        for (int i = 0; i < 3; ++i) lanes[i] = groups[i].Children;
    }

    public void Place(float position, Course course)
    {
        z = position;
        root.LocalTranslation = new(0, 0, z);
        var segment = course?.Next() ?? (Obstacles: "...", Trail: 1);
        row = segment.Obstacles;
        for (int lane = 0; lane < 3; ++lane)
            for (int kind = 0; kind < 3; ++kind)
                lanes[lane][kind].LocalTranslation = new(0, row[lane] == "CBS"[kind] ? 0 : -12, 0);

        // The opening stretch and menu have no active pickups.
        collected = course == null ? (1 << coins.Length) - 1 : 0;
        trailX = (segment.Trail - 1) * Course.LaneWidth;
        trail.LocalTranslation = new(trailX, course == null ? -12 : 0, 0);
        for (int i = 0; i < coins.Length; ++i)
        {
            float height = row[segment.Trail] == 'B' ? Arc[i] : .58f;
            coins[i].LocalRotation = Vector3.Zero;
            coins[i].LocalTranslation = new(0, height, 7 - i * 2.7f);
        }
    }

    // Preview traffic and a rising trail beside the runner on the title screen.
    public void Preview()
    {
        lanes[0][0].LocalTranslation = new(0, 0, 6);
        lanes[2][0].LocalTranslation = new(0, 0, 4);
        trail.LocalTranslation = Vector3.Zero;
        for (int i = 0; i < coins.Length; ++i)
            coins[i].LocalTranslation = new(.97f - i * .22f, .26f + i * .32f, 1.05f + i * 1.14f);
    }

    public bool Advance(float step, float loop, Course course, Vector3 feet, bool rolling, ref int count)
    {
        z += step;
        if (z > Course.Length) Place(z - loop, course);
        else root.LocalTranslation = new(0, 0, z);
        if (Math.Abs(z) > Course.Length * .5f) return true;

        for (int i = 0; i < coins.Length; ++i)
        {
            if ((collected & (1 << i)) != 0) continue;
            Vector3 p = coins[i].LocalTranslation;
            coins[i].LocalRotation = new(0, .76f * MathF.Sin(z * .54f + i), 0);
            if (Math.Abs(z + p.Z) > .84f || Math.Abs(feet.X - trailX) > .94f ||
                p.Y + .78f < feet.Y || p.Y > feet.Y + (rolling ? 1.05f : 1.8f)) continue;
            count++;
            collected |= 1 << i;
            coins[i].LocalTranslation = new(0, -12, 0);
        }

        // The controller resolves ground contact. Each obstacle has a simple
        // lane-space hit region, slightly inside the silhouette for near misses.
        for (int i = 0; i < 3; ++i)
        {
            if (Math.Abs(feet.X - (i - 1) * Course.LaneWidth) > 1.12f) continue;
            if (row[i] == 'C' && Math.Abs(z) < 1.72f) return false;
            if (row[i] == 'B' && Math.Abs(z) < .34f && feet.Y < .58f) return false;
            if (row[i] == 'S' && Math.Abs(z) < .34f && !rolling) return false;
        }
        return true;
    }
}
