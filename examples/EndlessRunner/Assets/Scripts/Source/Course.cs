using System;

namespace EndlessRunner;

// A row is read left to right. A dot is always a clear lane.
// C = car, B = low barrier, S = overhead sign.
internal sealed class Course
{
    public const float Length = 18, LaneWidth = 2.6f, TopSpeed = 13;
    static readonly string[] Rows = {
        "C..", ".B.", "..S", "C.S", ".CB", "B.C", "S.C", "BC.", ".SC", "C.C",
        "BS.", ".SB", "CC.", "S.B", "B.S", "C.S", "B.C"
    };

    readonly Random random;
    int previous, index;

    public Course(int seed) => random = new Random(seed);

    public (string Obstacles, int Trail) Next()
    {
        index++;
        if (index == 1) return (".BC", 1);
        if (index == 2) return ("C.S", 2);
        if (index == 3) return ("BC.", 2);

        string row = Rows[random.Next(Rows.Length)];
        if (random.Next(2) == 0) row = new string(new[] { row[2], row[1], row[0] });
        // Vary the route, but never send a coin trail through a vehicle.
        int lane = random.Next(3);
        if (lane == previous && random.Next(3) != 0) lane = (lane + 1) % 3;
        while (row[lane] == 'C') lane = (lane + 1) % 3;
        previous = lane;
        return (row, lane);
    }
}
