// Include inside EditorWorkflowSmoke. Exercise the existing three-across layout
// with the twelve original ordered pairs, then add another outbound edge.
static void StateLaneChecks()
{
    SkeletalGraph graph;
    graph.States.resize(4);
    for (unsigned from=0; from<4; ++from)
        for (unsigned to=0; to<4; ++to)
        {
            if (from==to) continue;
            SkeletalGraphTransition edge;
            edge.From = from;
            edge.To = to;
            edge.ID = "lane-" + std::to_string(from) + "-" + std::to_string(to);
            graph.Transitions.push_back(edge);
        }
    // Entry and editor selection have no part in the evaluated weights.
    for (size_t i=0; i<graph.States.size(); ++i) graph.States[i].ID = "custom-"+std::to_string(i);
    graph.Entry = 2;
    SkeletalGraphPlayback::Evaluation frame;
    frame.Active = 3;
    const auto inspect = [&] { return SkeletalGraphPanel::InspectMachine(graph,frame); };
    Check(!inspect().Source && inspect().Contribution("custom-2")==0,"Inactive machine lit a state");
    frame.MachineActive = true;
    Check(inspect().Contribution("custom-3")==1 && inspect().Contribution("custom-2")==0,"Activity followed entry");
    frame.Transitioning = true;
    frame.Destination = 1;
    frame.TransitionID = "lane-3-1";
    frame.Weight = .375f;
    const auto fade = inspect();
    Check(fade.Contribution("custom-3")==.625f && fade.Contribution("custom-1")==.375f &&
          fade.Contribution("custom-2")==0 && fade.Transition==frame.TransitionID,"Wrong crossfade route or weights");
    frame.MachineActive = false;
    Check(!inspect().Destination && inspect().Transition.empty(),"Bypassed machine showed old activity");
    frame.MachineActive = true;
    frame.Destination = 12;
    Check(!inspect().Source,"Invalid evaluation retained a lamp");
    graph.Entry = 0;
    std::cout << "PASS: machine activity, bypass, non-entry state and weighted transition identity\n";
    StateLanes map;
    auto verify = [&](float zoom) {
        map.Route();
        Check(!map.Dirty && map.Paths.size()==graph.Transitions.size(),"Incomplete lane cache");
        for (size_t i=0; i<map.Paths.size(); ++i)
        {
            const auto& path = map.Paths[i];
            const auto& points = path.Points;
            Check(points.size()>=2,"Missing transition path");
            auto boundary = [&](unsigned index, ImVec2 point) {
                const auto& card = map.Cards[index];
                const float d = std::min({std::abs(card.Min.x-point.x),std::abs(card.Max.x-point.x),
                                          std::abs(card.Min.y-point.y),std::abs(card.Max.y-point.y)});
                return d < .01f && point.x >= card.Min.x-.01f && point.x <= card.Max.x+.01f &&
                       point.y >= card.Min.y-.01f && point.y <= card.Max.y+.01f;
            };
            Check(boundary(path.From,points.front()) && boundary(path.To,points.back()),"Arrow detached from card");
            bool selected = false;
            for (size_t j=1; j<points.size(); ++j)
            {
                const auto a = points[j-1], b = points[j];
                for (unsigned state=0; state<map.Cards.size(); ++state)
                    if (state!=path.From && state!=path.To)
                        Check(!map.Cards[state].Crossed(a,b),"Transition crossed another card");
                for (float t : {.25f,.5f,.75f})
                    selected |= map.Pick({a.x+t*(b.x-a.x),a.y+t*(b.y-a.y)},8.f/zoom)==int(i);
            }
            Check(selected,"A lane has no independent hit target");
        }
    };
    for (unsigned extra=0; extra<2; ++extra)
    {
        if (extra)
        {
            auto parallel = graph.Transitions.front();
            parallel.ID = "parallel";
            graph.Transitions.push_back(parallel);
        }
        map.Reset(graph);
        for (unsigned i=0; i<4; ++i) map.Place(i,{float(i%3)*234,float(i/3)*202},{158,56});
        for (float zoom : {.5f,1.f,2.f}) verify(zoom);
        graph.Transitions.front().Fade += .01;
        map.Reset(graph);
        Check(!map.Dirty,"Fade edit invalidated lane geometry");
        map.Place(3,{-50,265},{158,56});
        Check(map.Dirty,"Position change skipped lane refresh");
        verify(1.f);
    }
    // Sample motions without bodies occupy no slots and introduce no obstacles.
    graph.Transitions.clear();
    for (unsigned from : {0u,1u,3u})
        for (unsigned to : {0u,1u,3u})
        {
            if (from==to) continue;
            SkeletalGraphTransition edge;
            edge.From=from;
            edge.To=to;
            edge.ID=std::to_string(from)+"-"+std::to_string(to);
            graph.Transitions.push_back(edge);
        }
    map.Reset(graph);
    unsigned slot=0;
    for (unsigned i : {0u,1u,3u})
    {
        const auto p=StateLanes::InitialPosition(slot++,3);
        map.Place(i,{p.x,p.y},{186,48});
    }
    verify(1.f);
    for (const auto& path : map.Paths)
        Check(path.Points.size()==2,"Unobstructed pair took a detour");
    const auto& upper = map.Paths.at(0).Points;
    const auto& lower = map.Paths.at(2).Points;
    Check(upper[0].x<upper[1].x && lower[0].x>lower[1].x && lower[0].y-upper[0].y>=14,
          "Opposing arrows must meet different parts of the card");
    const auto draft = map.Draft(0,1);
    Check(draft.Points.size()==2 && draft.Points[0].y<upper[0].y && map.Paths.size()==6,
          "Draft changed or obscured a published lane");

    graph.Transitions.resize(1);
    graph.States.resize(9);
    graph.Transitions[0].To=8;
    map.Reset(graph);
    for (unsigned i=0; i<9; ++i)
    {
        const auto p = StateLanes::InitialPosition(i,9);
        map.Place(i,{p.x,p.y},{186,48});
    }
    verify(1.f);
    map.Place(8,{0,0},{186,48});
    verify(1.f);
    map.Place(8,{70,14},{186,48});
    verify(1.f);
    std::cout << "PASS: dense map, straight reverse pairs, draft, parallel, coincident and occluded endpoints\n";
}
