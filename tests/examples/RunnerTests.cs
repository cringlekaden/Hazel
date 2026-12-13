using System;
using EndlessRunner;

internal static class RunnerTests
{
    public static void Run()
    {
        // Even after leaving a full-length car, two successive lane changes
        // plus 300 ms to react must fit before the next car at maximum pace.
        float gap = (Course.Length - 2 * 1.72f) / Course.TopSpeed;
        if (gap < .3f + 2 * .36f) throw new Exception("Insufficient lane change time");
        for (int seed = 1; seed <= 64; ++seed)
        {
            var a = new Course(seed);
            var b = new Course(seed);
            for (int i = 0; i < 1024; ++i)
            {
                var row = a.Next();
                if (row != b.Next() || row.Obstacles.Length != 3 || !row.Obstacles.Contains('.') ||
                    row.Obstacles[row.Trail] == 'C') throw new Exception($"Illegal route {seed}/{i}");
            }
        }
        Console.WriteLine("PASS: 65,536 reproducible three-lane rows with an open path and reachable trail");
    }
}
