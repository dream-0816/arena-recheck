"""Fixed seed, maps, players and seat rotations for both verification and local play."""
import collections
import random

SLOT = "deepseek"


def schedule(rows, size):
    pool = [(i,r) for i,r in enumerate(rows) if SLOT in r["names"]]
    if len(pool)!=19980 or len(set((r["run"],r["id"]) for _,r in pool))!=len(pool):
        raise ValueError("unexpected schedule")
    if size=="full":
        return pool
    rng = random.Random(1214)
    chosen = []
    for mode,n in ((0,2),(1,4)):
        games = [(i,r) for i,r in pool if r["mode"]==mode]
        strata = collections.defaultdict(list)
        for j in range(0,len(games),n):
            group = games[j:j+n]
            if {r["names"].index(SLOT) for _,r in group}!=set(range(n)):
                raise ValueError("missing seat")
            if len({(r["run"],r["map"],r["seed"],tuple(sorted(r["names"]))) for _,r in group})!=1:
                raise ValueError("invalid pairing")
            first = group[0][1]
            key = (first["map"],) if mode else (first["map"],next(s for s in first["names"] if s!=SLOT))
            strata[key].append(group)
        if size=="test":
            chosen.extend(next(iter(strata.values()))[0])
        else:
            for key in sorted(strata):
                for group in rng.sample(strata[key],16 if mode else 1):
                    chosen.extend(group)
    if len(chosen)!=(6 if size=="test" else 384):
        raise ValueError("bad sample size")
    return sorted(chosen)
