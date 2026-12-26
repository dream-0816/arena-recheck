#include "fight.hpp"
#include <chrono>
#include <algorithm>
#include <cmath>
using namespace fight;

struct A4 {
    i64 mx = 0, my = 0, act = 0, face = 0;
};
static inline Action toAct(const A4& a) {
    Action r; r.mx = a.mx; r.my = a.my; r.act = a.act; r.face = a.face; return r;
}
static inline A4 mkA(i64 mx, i64 my, i64 act, i64 face) { return A4{mx, my, act, face}; }

struct Bot {
    static const int SKILL = K_BLINK;
    static const int HS = 32;
    struct Rec {
        i64 t = -9999;
        Player p[MAXP];
        Obj objs[MAXOBJ];
        int no = 0;
    };
    Rec hist[HS];
    A4 lastA[HS];
    bool hasA[HS];
    int me = 0, n = 2, mode = 0, teamMe = 0;
    i64 guardMax = 1000, bodyH = 1800, halfW = 350, enBar = 1000, enMax = 3000;
    i64 stepBudgetUs = 6500;
    std::vector<std::vector<int>> navNext, navDist;

    int choose_skill(const GameInfo& gi) {
        return K_BLINK;
    }
    void init(const GameInfo& gi) {
        me = gi.me(); n = gi.n; mode = gi.cf.mode; teamMe = gi.team_of(me);
        guardMax = gi.cf.guard_max; bodyH = gi.cf.body_h; halfW = gi.cf.half_w;
        enBar = gi.cf.en_bar; enMax = gi.cf.en_max;
        for (int i = 0; i < HS; ++i) { hist[i].t = -9999; hasA[i] = false; }
        // Static platform graph for navigation (node 0 = ground, k+1 = plats[k]).
        const Map& Mp = gi.M();
        int NN = 1 + (int)Mp.plats.size();
        struct Node { i64 x0, x1, y; };
        std::vector<Node> nd(NN);
        nd[0] = {0, Mp.w, 0};
        for (int k = 0; k < (int)Mp.plats.size(); ++k)
            nd[k + 1] = {Mp.plats[k].x0, Mp.plats[k].x1, Mp.plats[k].y};
        auto gapx = [&](int a, int b) -> i64 {
            if (nd[a].x1 < nd[b].x0) return nd[b].x0 - nd[a].x1;
            if (nd[b].x1 < nd[a].x0) return nd[a].x0 - nd[b].x1;
            return 0;
        };
        const int INF = 1000000;
        navDist.assign(NN, std::vector<int>(NN, INF));
        navNext.assign(NN, std::vector<int>(NN, -1));
        for (int a = 0; a < NN; ++a) {
            navDist[a][a] = 0; navNext[a][a] = a;
            for (int b = 0; b < NN; ++b) {
                if (a == b) continue;
                i64 dy = nd[b].y - nd[a].y;
                bool ok = false;
                if (dy < -100) {
                    if (b == 0) ok = true;
                    else ok = gapx(a, b) <= (dy < -2800 ? 9500 : 5200);
                } else if (dy > 100) {
                    if (dy <= 4900) {
                        i64 reach = dy > 2700 ? 7200 : 4600;
                        ok = gapx(a, b) <= reach;
                    }
                } else {
                    ok = gapx(a, b) <= 5200;
                }
                if (ok) { navDist[a][b] = 1; navNext[a][b] = b; }
            }
        }
        for (int k = 0; k < NN; ++k)
            for (int a = 0; a < NN; ++a)
                for (int b = 0; b < NN; ++b)
                    if (navDist[a][k] < INF && navDist[k][b] < INF &&
                        navDist[a][k] + navDist[k][b] < navDist[a][b]) {
                        navDist[a][b] = navDist[a][k] + navDist[k][b];
                        navNext[a][b] = navNext[a][k];
                    }
    }
    int surfaceNode(const Game& g, const Player& P) const {
        if (P.plat >= -1) return (int)(P.plat + 1);
        i64 sy = g.surface_y(P.x, P.y);
        if (sy <= 0) return 0;
        const Map& Mp = g.M();
        for (int k = 0; k < (int)Mp.plats.size(); ++k)
            if (Mp.plats[k].y == sy && P.x >= Mp.plats[k].x0 && P.x <= Mp.plats[k].x1) return k + 1;
        return 0;
    }
    void nodeGeom(const Game& g, int node, i64& x0, i64& x1, i64& y) const {
        if (node <= 0) { x0 = 0; x1 = g.M().w; y = 0; return; }
        const Plat& q = g.M().plats[(size_t)(node - 1)];
        x0 = q.x0; x1 = q.x1; y = q.y;
    }
    i64 nodeAimX(const Game& g, int node, i64 curx) const {
        i64 x0, x1, y; nodeGeom(g, node, x0, x1, y);
        if (x1 - x0 < 1100) return (x0 + x1) / 2;
        i64 lo = x0 + 120, hi = x1 - 120;
        if (lo > hi) lo = hi = (x0 + x1) / 2;
        return iclamp(curx, lo, hi);
    }
    // 0 = not applicable, otherwise returns an action
    A4 navAct(const Game& g, const Player& P, const Player& Q, int dirx, int style) const {
        (void)style;
        const Map& Mp = g.M();
        auto geom = [&](int node, i64& x0, i64& x1, i64& y) {
            if (node <= 0) { x0 = 0; x1 = Mp.w; y = 0; }
            else { const Plat& q = Mp.plats[(size_t)(node - 1)]; x0 = q.x0; x1 = q.x1; y = q.y; }
        };
        bool pg = P.plat >= -1, qg = Q.plat >= -1;
        if (pg && qg) {
            int C = (int)(P.plat + 1);
            int T = (int)(Q.plat + 1);
            if (C == T) return A4{};
            int N = (C >= 0 && C < (int)navNext.size() && T >= 0 && T < (int)navNext[C].size()) ? navNext[C][T] : T;
            if (N < 0) N = T;
            i64 x0, x1, y; geom(N, x0, x1, y);
            i64 tx = nodeAimX(g, N, P.x);
            int tdir = tx >= P.x ? 1 : -1;
            if (P.plat >= 0 && P.y > y + 100) {
                // target platform is below us: drop through / walk off toward it
                if (P.st == S_IDLE) {
                    if (tx >= x0 && tx <= x1 && P.x >= x0 - 200 && P.x <= x1 + 200) return mkA(0, -1, 0, dirx);
                    if (P.x >= x0 && P.x <= x1) return mkA(0, -1, 0, dirx);
                    i64 cx0, cx1, cy; geom(C, cx0, cx1, cy);
                    if (P.x <= cx0 + 60 || P.x >= cx1 - 60) return mkA(tdir, 0, 0, tdir);
                    return mkA(tdir, -1, 0, tdir);
                }
                return mkA(tdir, 0, 0, dirx);
            }
            if (y > P.y + 100) {
                // need to jump up to the next platform
                i64 dx = tx - P.x;
                if (P.st == S_IDLE) {
                    if (iabs(dx) > 850) return mkA(tdir, 0, 0, tdir);
                    return mkA(iabs(dx) > 120 ? tdir : 0, 1, 0, dirx);
                }
                return mkA(tdir, 0, 0, dirx);
            }
            if (y < P.y - 100) {
                // same-ish level / fall target: walk and jump across gaps from platform edges
                i64 dx = tx - P.x;
                if (P.plat >= 0 && P.st == S_IDLE) {
                    i64 cx0, cx1, cy; geom(C, cx0, cx1, cy);
                    i64 edge = tdir > 0 ? cx1 : cx0;
                    if (iabs(edge - P.x) <= 450 && iabs(dx) > 600) return mkA(tdir, 1, 0, dirx);
                }
                return mkA(tdir, 0, 0, tdir);
            }
            // same height but different platform (there is a gap between segments)
            if (P.st == S_IDLE) {
                i64 cx0, cx1, cy; geom(C, cx0, cx1, cy);
                i64 edge = tdir > 0 ? cx1 : cx0;
                if (iabs(edge - P.x) <= 550) return mkA(tdir, 1, 0, dirx);
                return mkA(tdir, 0, 0, tdir);
            }
            return mkA(tdir, 0, 0, dirx);
        }
        if (!pg && P.st == S_IDLE) {
            // airborne: steer toward the next useful platform / the target
            int T = qg ? (int)(Q.plat + 1) : -1;
            int C = surfaceNode(g, P);
            int aimNode = T;
            if (T >= 0 && C >= 0 && C < (int)navNext.size() && T < (int)navNext[C].size()) {
                int N = navNext[C][T];
                if (N >= 0) {
                    i64 nx0, nx1, ny; geom(N, nx0, nx1, ny);
                    if (ny >= P.y - 500 && ny <= P.y + 4900) aimNode = N;
                }
            }
            i64 ax = Q.x, ay = Q.y;
            if (aimNode >= 0 && aimNode < (int)(1 + Mp.plats.size())) {
                ax = nodeAimX(g, aimNode, P.x);
                i64 x0, x1, y; geom(aimNode, x0, x1, y); ay = y;
            }
            i64 dx = ax - P.x;
            int mx = iabs(dx) > 80 ? sgn(dx) : 0;
            int my = 0;
            if (ay > P.y + 300 && P.jumps == 0 && P.jt >= g.cf.jump2_gap && P.vy < 230) my = 1;
            return mkA(mx, my, 0, dirx);
        }
        return A4{};
    }

    static inline int sgn(i64 v) { return (v > 0) - (v < 0); }

    int pickTarget(const Game& g, int seat) const {
        int best = -1;
        i64 bs = 0;
        for (int j = 0; j < g.n; ++j) {
            if (j == seat || !g.alive(j) || team(g.cf, seat) == team(g.cf, j)) continue;
            i64 dx = iabs(g.p[j].x - g.p[seat].x), dy = iabs(g.p[j].y - g.p[seat].y);
            i64 sc = dx + dy * 2;
            if (g.cf.ff) {
                sc -= (1000 - g.p[j].hp) * 2 / 3;
                if (g.invul(g.p[j])) sc += 2600;
                if (g.p[j].st == S_HIT || g.p[j].st == S_BREAK || g.p[j].st == S_LAND) sc -= 300;
            } else {
                sc -= (g.p[seat].hp - g.p[j].hp) / 8;
            }
            if (best < 0 || sc < bs) { best = j; bs = sc; }
        }
        return best;
    }

    static int attackMoveOf(const Player& P) { return attack_move(P.st); }

    // ---------- fast scripted policy used for rollouts and opponent macro models ----------
    A4 script(const Game& g, int seat, int style) const {
        const Config& cf = g.cf;
        const Player& P = g.p[seat];
        const MoveData* MV = cf.mv;
        if (P.st == S_KO || P.hp <= 0) return {};
        int ti = pickTarget(g, seat);
        if (ti < 0) return {};
        const Player& Q = g.p[ti];
        const i64 dx = iabs(Q.x - P.x);
        const i64 dy = Q.y - P.y;
        const int dirx = Q.x >= P.x ? 1 : -1;
        const int face = dirx;
        const bool gr = g.ground(P);
        const bool qalive = g.alive(ti);

        // Burst out of a combo.
        if ((P.st == S_HIT || P.st == S_AIRHIT || P.st == S_PULLED) && !P.kd &&
            P.en >= cf.en_bar && P.combo >= 1) {
            bool want = P.combo >= 3 || P.st == S_PULLED || P.hp <= 340 || (style == 2 && P.combo >= 2);
            if (style == 4) want = P.combo >= 4;
            if (want) return mkA(0, 0, A_BURST, 0);
        }

        // Cancel a connected hit into a combo.
        if (is_attack(P.st) && P.hit && P.f > MV[attackMoveOf(P)].s) {
            const MoveData& cm = MV[attackMoveOf(P)];
            if (P.hit == 1) {
                if (P.st == S_L1) return mkA(0, 0, A_LIGHT, 0);
                if (P.st == S_L2) {
                    if (P.en >= 3 * cf.en_bar && P.skill != K_COUNTER && style != 4) {
                        return mkA(0, 0, A_SUPER, 0);
                    }
                    return mkA(0, 0, A_HEAVY, 0);
                }
                if (P.st == S_AIRL) {
                    if (Q.y < P.y - 250 && Q.x > P.x - 900 && Q.x < P.x + 900) return mkA(0, -1, A_HEAVY, 0);
                    return mkA(0, 0, A_HEAVY, 0);
                }
                if (P.st == S_L3 || P.st == S_HEAVY || P.st == S_UPPER) {
                    if (P.st == S_UPPER && P.f > cm.s + cm.a) return mkA(0, 1, 0, 0);
                }
            } else if (P.hit == 2) {
                if (P.en >= 3 * cf.en_bar && (P.skill == K_BLINK || P.skill == K_RUSH) && style == 0)
                    return mkA(0, 0, A_SUPER, 0);
                if ((style == 0 || style == 3) && (P.st == S_L1 || P.st == S_L2)) {
                    // keep a tight blockstring on the first cancels, then stop at L3
                    if (P.st == S_L1) return mkA(0, 0, A_LIGHT, 0);
                    if (P.st == S_L2 && style == 3) return mkA(0, 0, A_LIGHT, 0);
                }
            }
            return {};
        }
        if (P.st == S_UPPER && P.hit == 1) {
            const MoveData& m = MV[M_UPPER];
            if (P.f > m.s + m.a) return mkA(0, 1, 0, 0);
        }

        if (!(P.st == S_IDLE || P.st == S_GUARD)) return {};

        // Active enemy projectiles / mines nearby.
        bool mineDanger = false;
        for (int k = 0; k < g.no; ++k) {
            const Obj& w = g.o[k];
            if (cf.ff || team(cf, (int)w.owner) != team(cf, seat)) {
                if (w.kind == O_MINE && w.arg == 1 && iabs(w.x - P.x) <= 950 && iabs(w.y - P.y) <= 350) {
                    mineDanger = true;
                }
                if (w.kind == O_ERUPT && iabs(w.x - P.x) <= 900 && P.y <= w.y + 1800 && P.y >= w.y - 400) {
                    mineDanger = true;
                }
                if (w.kind == O_WAVE && iabs(w.y - (P.y + 900)) <= 1200) {
                    i64 toward = (w.vx > 0 ? P.x - w.x : w.x - P.x);
                    if (toward >= -300 && toward <= 1300) mineDanger = true;
                }
            }
        }
        if (mineDanger && gr) {
            if (P.dcd == 0 && dx < 2200) return mkA(dirx, 0, A_DASH, face);
            if (style != 4 && P.st == S_IDLE) return mkA(dirx, 1, 0, face);
        }

        // Enemy counter stance.
        int stn = g.stance(Q);
        if (stn > 0) {
            if (stn == 1 && dx <= 1050 && iabs(dy) <= 280 && gr && Q.plat >= -1) {
                return mkA(0, 0, A_THROW, face);
            }
            if (dx < 1900) {
                if (P.dcd == 0 && gr && P.st == S_IDLE) return mkA(-dirx, 0, A_DASH, face);
                return mkA(-dirx, 0, 0, face);
            }
        }

        // Enemy throw incoming: attack beats throw, or jump away.
        if (Q.st == S_THROW && Q.f <= MV[M_THROW].s + 1 && dx <= 1150 && iabs(dy) <= 330) {
            if (gr && iabs(dy) <= 300 && dx <= 1250) return mkA(0, 0, A_LIGHT, face);
            if (gr && Q.f <= 2) return mkA(0, 1, 0, face);
        }

        // Super threats.
        if (Q.st == S_SUPER) {
            const MoveData& xm = MV[M_XBLINK + Q.skill];
            if (Q.f <= xm.s + 3) {
                if (Q.skill == K_BLINK) {
                    if (dx <= 7100) {
                        if (P.dcd == 0 && gr && Q.f >= 8) return mkA(-dirx, 0, A_DASH, face);
                        if (P.dcd == 0 && gr && Q.f >= 6 && Q.f < 8) return mkA(dirx, 0, A_GUARD, face);
                        if (Q.f >= 10 && gr && P.dcd == 0) return mkA(dirx, 0, A_DASH, face);
                    }
                } else if (Q.skill == K_RUSH) {
                    if (iabs(dy) <= 900 && dx <= 9500) {
                        if (P.dcd == 0 && gr && Q.f >= 5) return mkA(-dirx, 0, A_DASH, face);
                        if (gr && Q.f <= 4) return mkA(0, 1, 0, face);
                    }
                } else if (Q.skill == K_WAVE) {
                    if (iabs(dy) <= 1900) {
                        if (P.dcd == 0 && gr) return mkA(dirx, 0, A_DASH, face);
                        if (gr) return mkA(0, 1, 0, face);
                    }
                } else if (Q.skill == K_COUNTER) {
                    if (dx < 1900) {
                        if (P.st == S_IDLE) return mkA(0, 0, A_GUARD, face);
                        return mkA(-dirx, 0, 0, face);
                    }
                } else if (Q.skill == K_CHAIN) {
                    if (iabs((P.y + 1100) - (Q.y + 1100)) <= 1450 && dx <= 12500) {
                        if (gr && Q.f <= 5) return mkA(0, 1, 0, face);
                        if (P.dcd == 0 && gr && Q.f >= 4) return mkA(dirx, 0, A_DASH, face);
                    }
                } else if (Q.skill == K_MINE) {
                    if (iabs(dy) <= 500 && dx <= 10000 && Q.face != 0) {
                        if (P.dcd == 0 && gr && Q.f >= 5) return mkA(dirx, 0, A_DASH, face);
                        if (gr && Q.f <= 4) return mkA(0, 1, 0, face);
                    }
                }
            }
        }

        // Enemy melee / rush threat.
        bool qatk = is_attack(Q.st) || (Q.st == S_SKILL && Q.skill == K_RUSH);
        if (qatk) {
            int qmk = Q.st == S_SKILL ? M_RUSH : attackMoveOf(Q);
            const MoveData& qm = MV[qmk];
            const i64 qx0 = Q.x + Q.face * qm.x0, qx1 = Q.x + Q.face * qm.x1;
            const i64 lo = imin(qx0, qx1), hi = imax(qx0, qx1);
            bool xr = hi >= P.x - halfW - 250 && lo <= P.x + halfW + 250;
            bool yr = Q.y + qm.y1 >= P.y - 100 && Q.y + qm.y0 <= P.y + bodyH + 100;
            bool soon = Q.f <= qm.s + qm.a + 1;
            if (xr && yr && soon) {
                // fast attack can interrupt a slow startup
                if (gr && dx <= 1240 && iabs(dy) <= 300 && Q.f <= qm.s - 3 && style != 4) {
                    return mkA(0, 0, A_LIGHT, face);
                }
                bool blockable = (qmk != M_SLAM) && !(Q.st == S_SKILL && Q.skill == K_CHAIN);
                if (blockable && gr && (P.gd > 120 || style == 4)) {
                    return mkA(0, 0, A_GUARD, face);
                }
                if (!blockable && gr) {
                    const MoveData& cm = MV[M_CHAIN];
                    if (Q.st == S_SKILL && Q.skill == K_CHAIN && dx <= 10000 && soon) {
                        if (P.dcd == 0 && Q.f >= cm.s - 2) return mkA(dirx, 0, A_DASH, face);
                        if (P.st == S_IDLE) return mkA(0, 1, 0, face);
                    }
                    if (P.dcd == 0) return mkA(-dirx, 0, A_DASH, face);
                    return mkA(-dirx, 0, A_GUARD, face);
                }
            }
        }

        // If guarding and no immediate threat, release guard if we want to act.
        // Aerial attack if close enough.
        if (!gr && P.st == S_IDLE && !g.invul(Q) && dx <= 1100 && dy > -1300 && dy < 500) {
            if (dy < -200 && style != 1) return mkA(0, -1, A_HEAVY, face);
            return mkA(0, 0, A_LIGHT, face);
        }
        // Map-aware path navigation.
        if (!gr && P.st == S_IDLE) return navAct(g, P, Q, face, style);
        if (gr && !g.ground(Q)) {
            if (dy > 550 && P.st == S_IDLE) return mkA(sgn(Q.x - P.x), 1, 0, face);
            if (dy < -700 && P.plat >= 0 && P.st == S_IDLE) {
                if (dx < 1400) return mkA(0, -1, 0, face);
                return mkA(sgn(Q.x - P.x), 0, 0, face);
            }
        } else if (gr && Q.plat >= -1 && P.plat != Q.plat) {
            return navAct(g, P, Q, face, style);
        }

        const bool same = iabs(dy) <= 450;
        const bool qground = g.ground(Q);
        const bool qinv = g.invul(Q);

        // Distinct opponent temperaments for model rollouts.
        if (style == 1 && gr && Q.st == S_IDLE && stn == 0 && iabs(dy) < 450 && dx < 1500 && P.st == S_IDLE) {
            return mkA(0, 0, A_GUARD, face);
        }
        if (style == 2 && gr && P.st == S_IDLE && stn == 0 && !qinv && Q.st == S_IDLE && Q.plat >= -1 &&
            dx < 1750 && iabs(dy) < 550 && dx > 450) {
            int jd = (dx < 1050 || (Q.x > g.M().w / 2 && P.x > g.M().w / 2)) ? -1 : 1;
            return mkA(dirx * jd, 1, 0, face);
        }
        if (style == 4 && gr && P.st == S_IDLE && Q.st == S_IDLE && stn == 0 && dx < 1750 && dx > 850) {
            return mkA(0, 0, A_GUARD, face);
        }

        // Attacking while airborne.
        if (!gr && P.st == S_IDLE) {
            if (!qinv && dx <= 1100 && dy > -1300 && dy < 500) {
                if (dy < -200 && style != 1) return mkA(0, -1, A_HEAVY, face);
                return mkA(0, 0, A_LIGHT, face);
            }
            return mkA(sgn(Q.x - P.x), 0, 0, face);
        }

        if (qinv) {
            // wait / reposition while they are invulnerable
            if (dx > 1600) return mkA(dirx, 0, 0, face);
            if (P.st == S_IDLE && (P.gd < guardMax - 50 || style == 1)) return mkA(0, 0, A_GUARD, face);
            return mkA(0, 0, 0, face);
        }

        // Skill / super usage at range.
        bool skillReady = (P.en >= cf.en_bar && P.scd == 0);
        bool superReady = (P.en >= 3 * cf.en_bar);
        bool onG = gr;
        bool airOkNorm = g.skill_air_ok((int)P.skill, false);
        bool airOkSup = g.skill_air_ok((int)P.skill, true);
        int sk = (int)P.skill;

        if (superReady && !qinv && stn == 0) {
            const MoveData& xm = MV[M_XBLINK + sk];
            bool usable = onG || airOkSup;
            if (usable) {
                bool want = false;
                if (sk == K_BLINK) {
                    if (dx <= xm.rng - 150 && iabs(dy) <= 2500) want = (style != 4 || dx > 1800);
                } else if (sk == K_RUSH) {
                    i64 ty = Q.y;
                    (void)ty;
                    if (iabs(dy) <= 900 && dx <= 8800 && dx >= 900) want = true;
                } else if (sk == K_WAVE) {
                    if (onG && iabs(dy) <= 500 && dx >= 1400) want = true;
                } else if (sk == K_COUNTER) {
                    if (onG && dx <= 1200 && Q.st != S_KO) want = (style != 4);
                } else if (sk == K_CHAIN) {
                    if (iabs(P.y - Q.y) <= 1500 && dx <= 12500 && dx >= 900) want = true;
                } else if (sk == K_MINE) {
                    if (onG && iabs(dy) <= 500 && dx <= 9000 && Q.plat >= -1) want = true;
                }
                if (want) return mkA(0, 0, A_SUPER, face);
            }
        }
        if (skillReady && stn == 0) {
            bool usable = onG || airOkNorm;
            if (usable) {
                bool want = false;
                if (sk == K_BLINK) {
                    if (dx >= 1400 && dx <= 6500 && iabs(dy) <= 3500) {
                        want = (Q.st == S_HIT || Q.st == S_BREAK || Q.st == S_LAND || Q.st == S_GUARD || (qatk && dx < 2400) || (dx > 2600 && style != 4));
                    }
                } else if (sk == K_RUSH) {
                    if (onG && iabs(dy) <= 1300 && dx >= 1500 && dx <= 6200) {
                        want = (Q.plat >= -1 || Q.y < 1500) && style != 4;
                    }
                } else if (sk == K_CHAIN) {
                    if (iabs(P.y - Q.y) <= 1200 && dx >= 1600 && dx <= 9500) {
                        want = style != 4 || dx > 3000;
                    }
                } else if (sk == K_WAVE) {
                    if (iabs(dy) <= 700 && dx >= 2200 && dx <= 9500) {
                        want = (onG || airOkNorm) && (style != 4 || dx > 3500);
                    }
                } else if (sk == K_MINE) {
                    if (onG && iabs(dy) <= 600 && dx >= 1300 && dx <= 4500) {
                        want = style != 4 && (P.st == S_IDLE);
                    }
                } else if (sk == K_COUNTER) {
                    if (onG && dx <= 1350 && iabs(dy) <= 400 && style != 4 && Q.st != S_DOWN) {
                        bool aggro = (Q.st == S_L1 || Q.st == S_L2 || Q.st == S_HEAVY || Q.st == S_UPPER || qatk);
                        if (aggro || style == 3) want = true;
                    }
                }
                if (style == 3 && !want) {
                    if (sk == K_BLINK && dx >= 1200 && dx <= 6800 && iabs(dy) <= 3500) want = true;
                    else if (sk == K_RUSH && onG && dx >= 1200 && dx <= 6800 && iabs(dy) <= 1500) want = true;
                    else if (sk == K_CHAIN && dx >= 1200 && dx <= 9800 && iabs(P.y - Q.y) <= 1600) want = true;
                    else if (sk == K_WAVE && dx >= 1400 && dx <= 9800 && iabs(dy) <= 1000) want = true;
                    else if (sk == K_MINE && onG && dx >= 1000 && dx <= 6500 && iabs(dy) <= 700) want = true;
                    else if (sk == K_COUNTER && onG && dx <= 1600 && iabs(dy) <= 600) want = true;
                }
                if (want) return mkA(0, 0, A_SKILL, face);
            }
        }

        // Close combat decisions.
        if (same && iabs(dy) <= 350) {
            // Anti-air with upper if they jump in close.
            if (onG && !qground && dy > -200 && dy < 1300 && dx <= 1350 && Q.vy < 100 && style != 4) {
                return mkA(0, 1, A_HEAVY, face);
            }
            // Throw against a guard / break / landing.
            bool throwChance = (Q.st == S_GUARD || Q.st == S_GSTUN || Q.st == S_LAND || Q.st == S_BREAK || Q.st == S_JUMPSQ ||
                                (Q.st == S_DASH && !g.invul(Q)));
            if (onG && qground && dx <= 1080 && iabs(dy) <= 280 && Q.tprot == 0 && throwChance) {
                return mkA(0, 0, A_THROW, face);
            }
            // Basic attack range.
            if (onG && qground && dx <= 1290 && iabs(dy) <= 350) {
                if (Q.st == S_GUARD && Q.gd < 330 && dx <= 1600 && style != 1) return mkA(0, 0, A_HEAVY, face);
                // mix in throw occasionally at very close range if they are idle
                if (dx <= 1000 && iabs(dy) <= 280 && Q.tprot == 0 && Q.st == S_IDLE &&
                    ((style == 1 && dx < 900) || (style == 5 && ((g.t / 7) % 5 == 0)))) {
                    return mkA(0, 0, A_THROW, face);
                }
                return mkA(0, 0, A_LIGHT, face);
            }
            if (onG && qground && dx > 1290 && dx <= 1600 && style == 2) {
                return mkA(0, 0, A_HEAVY, face);
            }
        }

        if (style == 5 && onG && Q.plat >= -1 && P.st == S_IDLE && dx >= 1050 && dx < 3600 && iabs(dy) < 900) {
            if (P.dcd == 0) return mkA(dirx, 0, A_DASH, face);
            return mkA(dirx, 1, 0, face);
        }
        // Dash in to close large gaps, otherwise walk.
        if (onG && dx > 1800 && dx < 5500 && same && P.dcd == 0 && style != 4 && style != 1) {
            if (P.st == S_IDLE) return mkA(dirx, 0, A_DASH, face);
        }
        // Aerial attacks when jumping in.
        if (!gr && P.st == S_IDLE && dx <= 1100 && dy > -1000 && dy < 600) {
            return mkA(0, 0, A_LIGHT, face);
        }
        if (onG && dx > 400) return mkA(dirx, 0, 0, face);
        if (dx <= 400) {
            if (style == 1 || style == 4) return mkA(0, 0, A_GUARD, face);
            return mkA(0, 0, A_LIGHT, face);
        }
        return mkA(0, 0, 0, face);
    }

    // ---------- reconstruction ----------
    A4 macroAct(int macro, const Game& g, int ei, int mi, int stepIdx) const {
        (void)stepIdx;
        // Styles 0..5 use the scripted fighter with different temperaments.
        if (macro < 6) return script(g, ei, macro);
        // 6: hold guard / face
        if (macro == 6) {
            int ti = pickTarget(g, ei);
            int fc = ti >= 0 ? (g.p[ti].x >= g.p[ei].x ? 1 : -1) : 0;
            return mkA(0, 0, A_GUARD, fc);
        }
        // 7: approach and light
        if (macro == 7) {
            int ti = pickTarget(g, ei);
            if (ti < 0) return {};
            const Player& P = g.p[ei]; const Player& Q = g.p[ti];
            int fc = Q.x >= P.x ? 1 : -1;
            if (iabs(Q.x - P.x) <= 1250 && iabs(Q.y - P.y) <= 400) return mkA(0, 0, A_LIGHT, fc);
            return mkA(fc, 0, 0, fc);
        }
        // 8: retreat
        if (macro == 8) {
            int ti = pickTarget(g, ei);
            if (ti < 0) return {};
            int fc = g.p[ti].x >= g.p[ei].x ? 1 : -1;
            return mkA(-fc, 0, 0, fc);
        }
        // 9: approach and grab
        if (macro == 9) {
            int ti = pickTarget(g, ei);
            if (ti < 0) return {};
            const Player& P = g.p[ei]; const Player& Q = g.p[ti];
            int fc = Q.x >= P.x ? 1 : -1;
            if (iabs(Q.x - P.x) <= 1050 && iabs(Q.y - P.y) <= 300 && g.ground(P)) return mkA(0, 0, A_THROW, fc);
            return mkA(fc, 0, 0, fc);
        }
        // 10: jump in / aerial
        if (macro == 10) {
            int ti = pickTarget(g, ei);
            if (ti < 0) return {};
            const Player& P = g.p[ei]; const Player& Q = g.p[ti];
            int fc = Q.x >= P.x ? 1 : -1;
            if (!g.ground(P)) {
                if (iabs(Q.x - P.x) <= 1100) return mkA(0, 0, A_LIGHT, fc);
                return mkA(fc, 0, 0, fc);
            }
            if (iabs(Q.y - P.y) > 500 || iabs(Q.x - P.x) > 1300) return mkA(fc, 1, 0, fc);
            if (iabs(Q.x - P.x) <= 1250) return mkA(0, 0, A_LIGHT, fc);
            return mkA(fc, 0, 0, fc);
        }
        // 11: projectile / skill at every chance
        {
            int ti = pickTarget(g, ei);
            if (ti < 0) return {};
            const Player& P = g.p[ei]; const Player& Q = g.p[ti];
            int fc = Q.x >= P.x ? 1 : -1;
            if (g.ground(P) && P.en >= g.cf.en_bar && P.scd == 0 && iabs(Q.x - P.x) > 1300)
                return mkA(0, 0, A_SKILL, fc);
            if (iabs(Q.x - P.x) <= 1250 && iabs(Q.y - P.y) <= 400) return mkA(0, 0, A_LIGHT, fc);
            return mkA(fc, 0, 0, fc);
        }
    }

    i64 allyErr(const Player& P, const Player& R) const {
        i64 e = 0;
        e += iabs(P.hp - R.hp) * 30;
        e += iabs(P.en - R.en) / 2;
        e += iabs(P.gd - R.gd);
        e += iabs(P.x - R.x) / 4;
        e += iabs(P.y - R.y) / 4;
        e += (P.st != R.st) ? 400 : 0;
        e += (P.st == R.st) ? iabs(P.f - R.f) * 8 : 0;
        e += iabs(P.combo - R.combo) * 20;
        e += (P.hit != R.hit) ? 120 : 0;
        e += (P.sub != R.sub) ? 100 : 0;
        if (P.plat != R.plat) e += 60;
        return e;
    }
    i64 stateErrRec(const Game& g, const Rec& R, const Obs& o) const {
        i64 e = 0;
        for (int j = 0; j < n; ++j)
            if (o.ally(j)) e += allyErr(g.p[j], R.p[j]);
        return e;
    }
    i64 stateErr(const Game& g, const Obs& o) const {
        i64 e = 0;
        for (int j = 0; j < n; ++j)
            if (o.ally(j)) e += allyErr(g.p[j], o.p[j]);
        return e;
    }

    struct Particle { Game g; double w; };

    void buildParticles(const Obs& o, std::vector<Particle>& ps) {
        const Config& cf = info().cf;
        const i64 t = o.t;
        const i64 s = imax(0, t - cf.delay);
        int enemies = 0;
        for (int j = 0; j < n; ++j)
            if (j != me && !o.ally(j) && o.alive(j)) ++enemies;
        if (enemies == 0) {
            Particle p; p.g = Game(info(), o); p.w = 1.0; ps.push_back(p); return;
        }

        auto makeBase = [&]() {
            Obs ob;
            ob.t = s; ob.seat = me; ob.n = n;
            for (int j = 0; j < n; ++j) ob.side[j] = o.side[j];
            const Rec& rs = hist[s % HS];
            for (int j = 0; j < n; ++j) {
                if (o.ally(j)) {
                    if (rs.t == s) ob.p[j] = rs.p[j];
                    else ob.p[j] = o.p[j];
                } else {
                    ob.p[j] = o.p[j]; // enemy exact snapshot at time s
                }
            }
            if (rs.t == s) {
                for (int k = 0; k < rs.no; ++k) ob.objs.push_back(rs.objs[k]);
            } else {
                for (const Obj& w : o.objs) if (o.ally((int)w.owner)) ob.objs.push_back(w);
            }
            for (const Obj& w : o.objs)
                if (!o.ally((int)w.owner)) ob.objs.push_back(w);
            return Game(info(), ob);
        };

        bool canReplay = hist[s % HS].t == s;
        if (!canReplay || t == s) {
            Particle p; p.g = makeBase(); p.g.t = s;
            if (t == s) {
                for (int j = 0; j < n; ++j) if (o.ally(j)) p.g.p[j] = o.p[j];
                p.g.t = t;
            }
            p.w = 1.0; ps.push_back(p); return;
        }

        struct Cand { Game g; i64 err; double prior; };
        std::vector<Cand> cands;
        const int NMAC = 12;
        static const double priors[NMAC] = {1.6, 1.1, 0.9, 0.8, 0.55, 0.7, 0.7, 0.8, 0.4, 0.55, 0.65, 0.7};
        // build joint macro scenarios: homogeneous styles plus one-deviator variations
        std::vector<std::vector<int>> scen;
        std::vector<int> elist;
        for (int j = 0; j < n; ++j) if (j != me && !o.ally(j)) elist.push_back(j);
        for (int k = 0; k < NMAC; ++k) scen.push_back(std::vector<int>(elist.size(), k));
        if (elist.size() >= 2) {
            static const int alts[] = {1, 2, 3, 5, 6, 8, 9, 10, 11, 4};
            for (size_t e = 0; e < elist.size(); ++e) {
                for (int alt : alts) {
                    std::vector<int> v(elist.size(), 0);
                    v[e] = alt;
                    scen.push_back(v);
                }
            }
        }
        for (auto& mc : scen) {
            Game g = makeBase();
            bool ok = true;
            i64 errtot = 0;
            for (i64 r = s; r < t; ++r) {
                Action acts[MAXP];
                i64 rr = r % HS;
                if (hasA[rr]) acts[me] = toAct(lastA[rr]);
                else ok = false;
                for (int j = 0; j < n; ++j) {
                    if (j == me) continue;
                    if (o.ally(j)) acts[j] = toAct(script(g, j, 0));
                    else {
                        int idx = 0;
                        for (size_t e = 0; e < elist.size(); ++e) if (elist[e] == j) { idx = (int)e; break; }
                        acts[j] = toAct(macroAct(mc[idx], g, j, me, (int)(r - s)));
                    }
                }
                g.step(acts);
                i64 rn = r + 1;
                const Rec& rnrec = hist[rn % HS];
                if (rnrec.t == rn) {
                    // mismatch of our known team before snapping allies
                    errtot += stateErrRec(g, rnrec, o);
                    for (int j = 0; j < n; ++j) if (j != me && o.ally(j)) g.p[j] = rnrec.p[j];
                    // snap ally-owned objects to their known actual ones
                    int wno = 0; Obj wo[MAXOBJ];
                    for (int k = 0; k < g.no; ++k) if (!o.ally((int)g.o[k].owner)) wo[wno++] = g.o[k];
                    for (int k = 0; k < rnrec.no && wno < MAXOBJ; ++k) wo[wno++] = rnrec.objs[k];
                    g.no = wno; for (int k = 0; k < wno; ++k) g.o[k] = wo[k];
                }
            }
            if (!ok) continue;
            errtot += stateErr(g, o);
            double pr = 1.0;
            for (size_t e = 0; e < mc.size(); ++e) {
                double mp = priors[mc[e]];
                int j = elist[e];
                i64 st0 = o.p[j].st;
                if (st0 == S_GUARD) {
                    if (mc[e] == 6 || mc[e] == 1 || mc[e] == 4) mp *= 2.4;
                    else mp *= 0.72;
                } else if (st0 == S_AIRL || st0 == S_AIRH || st0 == S_SLAM) {
                    if (mc[e] == 10 || mc[e] == 2 || mc[e] == 0) mp *= 1.3;
                }
                pr *= mp;
            }
            if (!mc.empty()) pr = std::pow(pr, 1.0 / (double)mc.size());
            cands.push_back({g, errtot, pr});
        }
        if (cands.empty()) {
            Particle p; p.g = Game(info(), o); p.w = 1.0; ps.push_back(p); return;
        }
        i64 minErr = cands[0].err;
        for (auto& c : cands) minErr = imin(minErr, c.err);
        // if some hypothesis exactly matches our current state, strongly prefer exact matches
        double sumW = 0;
        std::vector<Cand> kept;
        for (auto& c : cands) {
            i64 de = c.err - minErr;
            if (de > 900) continue;
            double w = c.prior * std::exp(-(double)de / 220.0);
            if (minErr == 0 && c.err != 0) w *= 0.03;
            c.prior = w;
            sumW += w;
            kept.push_back(c);
        }
        if (kept.empty()) { kept.push_back(cands[0]); sumW = 1; }
        // deduplicate by enemy state signature
        auto sigOf = [&](const Game& g) {
            std::string sig;
            for (int j = 0; j < n; ++j) {
                if (j == me || o.ally(j)) continue;
                const Player& P = g.p[j];
                sig += std::to_string(P.x) + "," + std::to_string(P.y) + "," + std::to_string(P.vx) + "," +
                       std::to_string(P.vy) + "," + std::to_string(P.face) + "," + std::to_string(P.st) + "," +
                       std::to_string(P.f) + "," + std::to_string(P.len) + "," + std::to_string(P.hp) + "," +
                       std::to_string(P.en) + "," + std::to_string(P.gd) + "," + std::to_string(P.sub) + "," +
                       std::to_string(P.plat) + "," + std::to_string(P.hit) + "," + std::to_string(P.inv) + "," +
                       std::to_string(P.combo) + "," + std::to_string(P.dcd) + "," + std::to_string(P.scd) + "," +
                       std::to_string(P.lk) + ";" + std::to_string(P.skill) + "|";
            }
            for (int k = 0; k < g.no; ++k) if (!o.ally((int)g.o[k].owner))
                sig += std::to_string(g.o[k].kind) + ":" + std::to_string(g.o[k].x) + ":" + std::to_string(g.o[k].y) + ",";
            return sig;
        };
        std::vector<Particle> tmp;
        std::vector<std::string> sigs;
        for (auto& c : kept) {
            // repair our own and known teammates' exact current states
            Game& g = c.g;
            g.t = t;
            g.p[me] = o.me();
            for (int j = 0; j < n; ++j) if (o.ally(j)) g.p[j] = o.p[j];
            // replace ally-owned objects with current exact ones
            int wno = 0; Obj wo[MAXOBJ];
            for (int k = 0; k < g.no; ++k) if (!o.ally((int)g.o[k].owner)) wo[wno++] = g.o[k];
            for (const Obj& w : o.objs) if (o.ally((int)w.owner)) { if (wno < MAXOBJ) wo[wno++] = w; }
            g.no = wno; for (int k = 0; k < wno; ++k) g.o[k] = wo[k];
            g.over = false; g.winner = -1; g.reason = 0;
            std::string sig = sigOf(g);
            bool merged = false;
            for (size_t i = 0; i < sigs.size(); ++i) if (sigs[i] == sig) { tmp[i].w += c.prior; merged = true; break; }
            if (!merged) { Particle pp; pp.g = g; pp.w = c.prior; tmp.push_back(pp); sigs.push_back(sig); }
        }
        // sort by weight descending, cap at 5 particles
        std::sort(tmp.begin(), tmp.end(), [](const Particle& a, const Particle& b) { return a.w > b.w; });
        if (tmp.size() > 5) tmp.resize(5);
        double ww = 0; for (auto& p : tmp) ww += p.w;
        if (ww <= 0) ww = 1;
        for (auto& p : tmp) { p.w /= ww; ps.push_back(p); }
    }

    // ---------- evaluation ----------
    double evalState(const Game& g, int seat) const {
        const Config& cf = g.cf;
        const Player& P = g.p[seat];
        const bool meAlive = g.alive(seat);
        if (g.cf.mode == 2) {
            // team sum of hp, with bonus if opponents all dead / own team alive
            double mine = 0, theirs = 0;
            bool anyAlly = false, anyEnemy = false;
            for (int j = 0; j < g.n; ++j) {
                if (team(cf, j) == team(cf, seat)) {
                    if (g.alive(j)) { mine += g.p[j].hp; anyAlly = true; }
                    else mine -= 50; // dead teammate penalty small
                } else {
                    if (g.alive(j)) { theirs += g.p[j].hp; anyEnemy = true; }
                }
            }
            double sc = (mine - theirs) * 10.0;
            if (!anyEnemy && anyAlly) sc += 200000.0;
            if (!anyAlly) sc -= 200000.0;
            if (g.over) {
                int wt = g.winner_team;
                if (wt >= 0 && team(cf, seat) == wt) sc += 300000.0;
                else if (wt >= 0) sc -= 300000.0;
            }
            sc += P.en * 0.04;
            // engage rather than hiding while allies do all the fighting
            i64 md = 1000000000LL;
            for (int j = 0; j < g.n; ++j)
                if (g.alive(j) && team(cf, j) != team(cf, seat))
                    md = imin(md, iabs(g.p[j].x - P.x) + iabs(g.p[j].y - P.y));
            if (md < 100000000 && g.alive(seat)) sc -= (double)md * 0.045;
            auto hurtPen = [&](const Player& R) {
                double v = 0;
                if (R.st == S_HIT || R.st == S_AIRHIT || R.st == S_LOCKED || R.st == S_PULLED || R.st == S_THROWN)
                    v -= 120.0 + R.combo * 70.0;
                if (R.st == S_DOWN) v -= 50.0;
                if (R.st == S_GSTUN || R.st == S_BREAK) v -= 70.0;
                return v;
            };
            sc += hurtPen(P) * 0.5;
            for (int j = 0; j < g.n; ++j)
                if (g.alive(j) && team(cf, j) != team(cf, seat)) sc -= hurtPen(g.p[j]) * 0.5;
            return sc;
        }
        if (g.cf.mode == 1) {
            // ffa: survival primary, damage/kills secondary, rank at timeout
            double aliveEnemy = 0; int cntE = 0;
            double ehp = 0;
            for (int j = 0; j < g.n; ++j) if (j != seat) {
                if (g.alive(j)) { ++cntE; ehp += g.p[j].hp; aliveEnemy += 1; }
            }
            double sc = (meAlive ? P.hp : 0) * 11.0 - ehp * 4.0 - aliveEnemy * 380.0;
            if (P.en < 3000) sc += P.en * 0.05;
            if (meAlive && cntE == 0) sc += 250000.0;
            if (!meAlive) sc -= 180000.0;
            if (g.over) {
                int rk[MAXP]; g.ranks(rk);
                sc += (g.n + 1 - rk[seat]) * 4000.0;
            }
            // being in an active combo is bad
            if (P.st == S_HIT || P.st == S_AIRHIT || P.st == S_LOCKED || P.st == S_PULLED || P.st == S_THROWN)
                sc -= 150.0 * P.combo;
            return sc;
        }
        // duel (or 1v1 in team mode already handled above if mode 2)
        int oi = -1;
        for (int j = 0; j < g.n; ++j) if (j != seat && team(cf, j) != team(cf, seat)) { oi = j; break; }
        if (oi < 0) return 0;
        const Player& Q = g.p[oi];
        double sc = (P.hp - Q.hp) * 12.0;
        sc += (P.en - Q.en) * 0.35;
        sc += (P.gd - Q.gd) * 0.015;
        if (!g.alive(oi)) sc += 300000.0 + P.hp;
        if (!g.alive(seat)) sc -= 300000.0;
        if (g.over) {
            if (g.alive(seat) && !g.alive(oi)) sc += 200000.0;
            else if (!g.alive(seat) && g.alive(oi)) sc -= 200000.0;
            else if (P.hp > Q.hp) sc += 80000.0;
        }
        // reward having opponent in a vulnerable / combo state, penalize own
        auto hurtVal = [&](const Player& R, int sgn2) {
            double v = 0;
            if (R.st == S_HIT || R.st == S_AIRHIT || R.st == S_LOCKED || R.st == S_PULLED || R.st == S_THROWN)
                v -= 110.0 + R.combo * 70.0;
            if (R.st == S_DOWN) v -= 70.0;
            if (R.st == S_GETUP) v += 20.0;
            if (R.st == S_GSTUN || R.st == S_BREAK) v -= 90.0;
            if (R.st == S_LAND) v -= 50.0;
            return v * sgn2;
        };
        sc += hurtVal(P, 0.6) - hurtVal(Q, 0.8);
        // distance preference: close enough to threaten but not too strict
        i64 d = iabs(P.x - Q.x) + iabs(P.y - Q.y);
        if (P.st == S_IDLE && Q.st == S_IDLE) sc -= d * 0.02;
        return sc;
    }

    // ---------- main ----------
    Action decide(const Obs& o) {
        using clk = std::chrono::steady_clock;
        auto t0 = clk::now();
        const Config& cf = info().cf;
        const i64 t = o.t;
        const int slot = (int)(t % HS);
        // record exact allied state at step t
        {
            Rec& R = hist[slot];
            R.t = t;
            for (int j = 0; j < n; ++j) if (o.ally(j)) R.p[j] = o.p[j];
            R.no = 0;
            for (const Obj& w : o.objs) if (o.ally((int)w.owner)) { if (R.no < MAXOBJ) R.objs[R.no++] = w; }
        }

        std::vector<Particle> ps;
        buildParticles(o, ps);

        const Player& P = o.me();
        // decide facing direction from weighted predicted enemies
        int dirPred = 0;
        {
            double sx = 0, sw = 0;
            for (auto& pp : ps) {
                int k = pickTarget(pp.g, me);
                if (k >= 0) { sx += (double)(pp.g.p[k].x - P.x) * pp.w; sw += pp.w; }
            }
            if (sw > 0 && sx != 0) dirPred = sx > 0 ? 1 : -1;
            else {
                int k = o.nearest();
                if (k >= 0) dirPred = o.p[k].x >= P.x ? 1 : -1;
                else dirPred = (int)P.face;
            }
        }
        int nearestObs = o.nearest();
        bool hasEnemy = nearestObs >= 0;
        for (auto& pp : ps) if (pp.g.alive(me) && pickTarget(pp.g, me) >= 0) hasEnemy = true;

        // Build candidate immediate actions.
        std::vector<A4> cand;
        auto add = [&](i64 mx, i64 my, i64 act, i64 face) { cand.push_back(mkA(mx, my, act, face)); };
        add(0, 0, 0, dirPred);
        add(0, 0, A_GUARD, dirPred);
        add(0, 0, A_GUARD, -dirPred);
        add(dirPred, 0, 0, dirPred);
        add(-dirPred, 0, 0, dirPred);
        bool freeState = (P.st == S_IDLE || P.st == S_GUARD);
        if (freeState) {
            bool canJump = (P.plat >= -1) || (P.st == S_IDLE && P.jumps == 0 && P.jt >= cf.jump2_gap);
            if (canJump) {
                add(dirPred, 1, 0, dirPred);
                add(0, 1, 0, dirPred);
                add(-dirPred, 1, 0, dirPred);
            }
            if (P.plat >= 0 && P.st == S_IDLE) add(0, -1, 0, dirPred);
            add(0, 0, A_LIGHT, dirPred);
            add(0, 0, A_LIGHT, -dirPred);
            add(0, 0, A_HEAVY, dirPred);
            if (P.plat >= -1) {
                add(0, 1, A_HEAVY, dirPred);
                add(0, 0, A_THROW, dirPred);
            } else {
                add(0, -1, A_HEAVY, dirPred);
            }
            if (P.dcd == 0 && P.plat >= -1) { add(dirPred, 0, A_DASH, dirPred); add(-dirPred, 0, A_DASH, dirPred); }
            bool airSk = (P.skill == K_BLINK || P.skill == K_WAVE || P.skill == K_CHAIN || P.skill == K_MINE);
            bool airX = (P.skill == K_BLINK || P.skill == K_CHAIN);
            if (P.en >= cf.en_bar && P.scd == 0 && (P.plat >= -1 || airSk)) add(0, 0, A_SKILL, dirPred);
            if (P.en >= 3 * cf.en_bar && (P.plat >= -1 || airX)) add(0, 0, A_SUPER, dirPred);
        }
        if ((P.st == S_HIT || P.st == S_AIRHIT || P.st == S_PULLED) && !P.kd && P.en >= cf.en_bar && P.combo >= 1 &&
            (P.combo >= 3 || P.hp <= 360 || P.st == S_PULLED)) add(0, 0, A_BURST, 0);
        // combo cancels are handled together with any state action; add key options
        if (is_attack(P.st) && P.hit) {
            add(0, 0, A_LIGHT, dirPred);
            add(0, 0, A_HEAVY, dirPred);
            add(0, 1, A_HEAVY, dirPred);
            add(0, -1, A_HEAVY, dirPred);
            add(0, 0, A_SKILL, dirPred);
            add(0, 0, A_SUPER, dirPred);
            add(0, 0, 0, dirPred);
        }
        if (P.st == S_UPPER) { add(0, 1, 0, dirPred); add(0, 0, 0, dirPred); }
        // dedup identical
        std::vector<A4> uc;
        for (auto& a : cand) {
            bool dup = false;
            for (auto& b : uc) if (a.mx == b.mx && a.my == b.my && a.act == b.act && a.face == b.face) { dup = true; break; }
            if (!dup) uc.push_back(a);
        }
        cand.swap(uc);
        auto actPrio = [](int act) {
            switch (act) {
                case A_GUARD: return 0;
                case A_NONE: return 1;
                case A_LIGHT: return 2;
                case A_HEAVY: return 3;
                case A_THROW: return 4;
                case A_SKILL: return 5;
                case A_SUPER: return 6;
                case A_DASH: return 7;
                case A_BURST: return 8;
                default: return 9;
            }
        };
        std::stable_sort(cand.begin(), cand.end(), [&](const A4& a, const A4& b) {
            int pa = actPrio((int)a.act), pb = actPrio((int)b.act);
            if (pa != pb) return pa < pb;
            return a.my > b.my;
        });

        const int H = (n <= 2 ? 42 : 20);
        const int NSL = 4;
        const double styleW[NSL] = {0.46, 0.24, 0.16, 0.14};
        auto elapsed = [&]() {
            return std::chrono::duration<double, std::micro>(clk::now() - t0).count();
        };
        auto rollout = [&](const Particle& part, int ci, int stl, int horizon) {
            const A4& ca = cand[ci];
            Game rs = part.g;
            if (rs.over) return evalState(rs, me);
            Action acts[MAXP];
            for (int j = 0; j < n; ++j) {
                if (j == me) acts[j] = toAct(ca);
                else if (o.ally(j)) acts[j] = toAct(script(rs, j, 0));
                else acts[j] = toAct(script(rs, j, stl));
            }
            rs.step(acts);
            for (int h = 1; h < horizon && !rs.over; ++h) {
                for (int j = 0; j < n; ++j) {
                    if (j == me) acts[j] = toAct(script(rs, j, 0));
                    else if (o.ally(j)) acts[j] = toAct(script(rs, j, 0));
                    else acts[j] = toAct(script(rs, j, stl));
                }
                rs.step(acts);
            }
            return evalState(rs, me);
        };
        // Phase 1: short rollout of every candidate over all particles, two opposing styles.
        const int H1 = (n <= 2 ? 12 : 7);
        std::vector<double> rough(cand.size(), -1e300);
        for (size_t ci = 0; ci < cand.size(); ++ci) {
            if (elapsed() > stepBudgetUs * 0.46) break;
            double sc = 0, ws = 0;
            for (auto& part : ps) {
                for (int stl = 0; stl < 2; ++stl) {
                    double s0 = rollout(part, (int)ci, stl, H1);
                    double w = part.w * (stl == 0 ? 0.62 : 0.38);
                    sc += w * s0; ws += w;
                    if (elapsed() > stepBudgetUs * 0.46) break;
                }
                if (elapsed() > stepBudgetUs * 0.46) break;
            }
            if (ws > 0) rough[ci] = sc / ws;
        }
        std::vector<int> ord(cand.size());
        for (size_t i = 0; i < ord.size(); ++i) ord[i] = (int)i;
        std::sort(ord.begin(), ord.end(), [&](int a, int b) { return rough[a] > rough[b]; });
        const int TOPK = (n <= 2 ? 12 : 9);
        double bestScore = -1e300;
        A4 bestA = cand.empty() ? A4{} : cand[ord.empty() ? 0 : ord[0]];
        bool timedOut = false;
        bool haveBest = false;
        for (int oi = 0; oi < (int)ord.size() && oi < TOPK; ++oi) {
            int ci = ord[oi];
            double score = 0, wsum = 0;
            for (auto& part : ps) {
                for (int stl = 0; stl < NSL; ++stl) {
                    double s0 = rollout(part, ci, stl, H);
                    score += part.w * styleW[stl] * s0;
                    wsum += part.w * styleW[stl];
                    if (elapsed() > stepBudgetUs) { timedOut = true; break; }
                }
                if (timedOut) break;
            }
            if (timedOut) break;
            if (wsum > 0) score /= wsum;
            if (!haveBest || score > bestScore) { bestScore = score; bestA = cand[ci]; haveBest = true; }
        }
        // Safety fallback if there was no useful candidate
        Action out = toAct(bestA);
        if (o.grouped) {
            int tg = -1;
            if (!ps.empty()) tg = pickTarget(ps[0].g, me);
            if (tg >= 0) out.msg = Message{1, 0, tg};
        }
        if (t == 0) {
            out.say = "风起，出招吧";
            out.last_words = "这一局，算你狠";
            out.victory = "承让，下一场更快";
        } else if (bestA.act == A_SUPER) {
            out.say = "镜花水月！";
        }
        // store our chosen action for future delay reconstruction
        lastA[slot] = bestA; hasA[slot] = true;
        return out;
    }
};

FIGHT_MAIN(Bot)
