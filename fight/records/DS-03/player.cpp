#include "fight.hpp"
#include <chrono>
using namespace fight;

struct Bot {
    int choose_skill(const GameInfo& gi) {
        // 单挑用瞬身（绕背/连段/大招锁人最稳）；混战用锁链（远程抓人 + 硬直，便于抢击杀）；
        // 组队和 Boss 战用瞬身，避免锁链把队友一起串起来。
        if (gi.cf.mode == 1) return K_CHAIN;
        return K_BLINK;
    }
    static const int RING = 64;

    struct Hist {
        i64 t = -1;
        Player p[MAXP];
        Obj objs[MAXOBJ];
        int no = 0;
    };
    Hist hist[RING];
    Action myActs[RING];
    int mySeat = 0;
    int nP = 2;
    int mode = 0;
    i64 myTeam = 0;
    static const int NV = 5;
    int predStyle[6] = {0, 1, 2, 0, 0, 0};
    int predViewDelay[6] = {6, 6, 3, 6, 6, 6};
    Player predHist[RING][6][MAXP];
    i64 predHistT[RING];
    double modelErr[6] = {800, 800, 800, 800, 800, 800};

    void init(const GameInfo& gi) {
        mySeat = gi.me();
        nP = gi.n;
        mode = (int)gi.cf.mode;
        myTeam = gi.team_of(mySeat);
        for (int i = 0; i < RING; ++i) { hist[i].t = -1; hist[i].no = 0; myActs[i] = Action(); predHistT[i] = -1; }
        for (int v = 0; v < NV; ++v) modelErr[v] = 800;
    }

    static i64 sign(i64 v) { return v > 0 ? 1 : (v < 0 ? -1 : 0); }
    static bool isAlly(const Obs& o, int j) { return o.ally(j); }
    bool allyOf(int j) const { return fight::team(info().cf, j) == myTeam; }

    // ------------------------------------------------------------ 历史记录与局面重建
    void recordNow(const Obs& o) {
        Hist& h = hist[o.t % RING];
        h.t = o.t;
        h.no = 0;
        for (int j = 0; j < o.n; ++j)
            if (isAlly(o, j)) h.p[j] = o.p[j];
        for (const Obj& w : o.objs)
            if (isAlly(o, (int)w.owner) && h.no < MAXOBJ) h.objs[h.no++] = w;
        // 敌人当前观察是 tt = t - delay 时刻的真实状态，按真实时刻存下来供延迟视图使用
        i64 tt = imax(0, o.t - info().cf.delay);
        Hist& he = hist[tt % RING];
        if (he.t == tt) {
            for (int j = 0; j < o.n; ++j)
                if (!isAlly(o, j)) he.p[j] = o.p[j];
        }
    }

    Action inferAllyAction(const Player& A, const Player& B) {
        Action a;
        if (B.st != A.st) {
            switch (B.st) {
                case S_GUARD: a.act = A_GUARD; break;
                case S_JUMPSQ: a.my = 1; a.mx = sign(B.x - A.x); break;
                case S_L1: case S_L2: case S_L3: case S_AIRL: a.act = A_LIGHT; break;
                case S_HEAVY: case S_AIRH: a.act = A_HEAVY; break;
                case S_UPPER: a.act = A_HEAVY; a.my = 1; break;
                case S_SLAM: a.act = A_HEAVY; a.my = -1; break;
                case S_THROW: a.act = A_THROW; break;
                case S_DASH: a.act = A_DASH; a.mx = sign(B.x - A.x); if (!a.mx) a.mx = B.face; break;
                case S_SKILL: a.act = A_SKILL; break;
                case S_SUPER: a.act = A_SUPER; break;
                case S_BURST: a.act = A_BURST; break;
                default: break;
            }
        }
        if (a.act == 0) {
            i64 dx = B.x - A.x;
            if (dx > 30) a.mx = 1; else if (dx < -30) a.mx = -1;
            if (A.st == S_IDLE && B.st == S_JUMPSQ) a.my = 1;
            if (A.plat >= 0 && B.plat == -2 && B.y < A.y && B.vy <= 0 && a.my == 0) a.my = -1;
            if (A.plat == -2 && B.plat == -2 && B.vy > A.vy + 150) a.my = 1;
        }
        if (B.face != A.face) a.face = B.face;
        return a;
    }

    void updateModelErr(const Obs& o) {
        if (info().cf.delay <= 0) return;
        i64 tt = imax(0, o.t - info().cf.delay);
        if (tt < 1) return;
        int slot = (int)(tt % RING);
        if (predHistT[slot] != tt) return;
        int ne = 0;
        for (int j = 0; j < o.n; ++j) if (!isAlly(o, j)) ++ne;
        if (ne == 0) return;
        for (int v = 0; v < NV; ++v) {
            double err = 0;
            for (int j = 0; j < o.n; ++j) {
                if (isAlly(o, j)) continue;
                const Player& A = predHist[slot][v][j];
                const Player& B = o.p[j];
                bool aAlive = A.st != S_KO && A.hp > 0;
                bool bAlive = B.st != S_KO && B.hp > 0;
                if (aAlive != bAlive) err += 1500;
                err += (double)(iabs(A.x - B.x) + iabs(A.y - B.y));
                if (A.st != B.st) err += 650.0;
                err += (double)iabs(A.hp - B.hp) * 2.5;
                if (A.face != B.face) err += 120.0;
                err += (double)iabs(A.en - B.en) * 0.08;
            }
            err /= (double)ne;
            modelErr[v] = modelErr[v] * 0.82 + err * 0.18;
            if (modelErr[v] < 25) modelErr[v] = 25;
            if (modelErr[v] > 30000) modelErr[v] = 30000;
        }
    }

    // 从 t-delay 的确定局面，用几种敌人行为假设推到当前
    void buildPredictions(const Obs& o, Game* out, int& nout) {
        const i64 t = o.t;
        const i64 d = info().cf.delay;
        const i64 tt = imax(0, t - d);
        Obs base;
        base.t = tt;
        base.seat = o.seat;
        base.n = o.n;
        base.grouped = o.grouped;
        for (int j = 0; j < MAXP; ++j) base.side[j] = o.side[j];
        const Hist& h = hist[tt % RING];
        for (int j = 0; j < o.n; ++j) {
            if (isAlly(o, j)) base.p[j] = (h.t == tt ? h.p[j] : o.p[j]);
            else base.p[j] = o.p[j];
        }
        for (int k = 0; k < o.n; ++k) {
            // 己方物件用当时记录的；敌方物件在观察里本来就是 tt 时刻的
        }
        for (int k = 0; k < (h.t == tt ? h.no : 0); ++k) base.objs.push_back(h.objs[k]);
        for (const Obj& w : o.objs)
            if (!isAlly(o, (int)w.owner)) base.objs.push_back(w);

        Game g0(info(), base);
        g0.t = tt;

        static const int rwStyle[6] = {0, 1, 2, 3, 4, 1};
        static const int rollStyle[6] = {0, 1, 2, 0, 0, 0};
        static const int rwDelay[6] = {6, 6, 3, 6, 6, 0};
        static const int rollDelay[6] = {6, 6, 3, 6, 6, 6};
        int nv = (t > tt) ? NV : 1;
        nout = 0;
        for (int v = 0; v < nv; ++v) {
            predStyle[v] = rollStyle[v];
            predViewDelay[v] = rollDelay[v];
            Game g = g0;
            for (i64 s = tt; s < t; ++s) {
                Action acts[MAXP];
                const Hist& hs = hist[(s + 1) % RING];
                const Hist& hp = hist[s % RING];
                for (int i = 0; i < o.n; ++i) {
                    if (!g.alive(i)) continue;
                    if (i == mySeat) {
                        acts[i] = myActs[s % RING];
                    } else if (allyOf(i)) {
                        if (hp.t == s && hs.t == s + 1) acts[i] = inferAllyAction(hp.p[i], hs.p[i]);
                        else acts[i] = policy(g, i, 0);
                    } else {
                        // 敌人做决定时只能看到对手若干步以前的样子
                        i64 s2 = imax(0, s - rwDelay[v]);
                        const Hist& hd = hist[s2 % RING];
                        Player saved[MAXP];
                        bool sw[MAXP] = {};
                        for (int j = 0; j < o.n; ++j) {
                            if (j != i && team(info().cf, j) != team(info().cf, i)) {
                                saved[j] = g.p[j];
                                if (hd.t == s2) g.p[j] = hd.p[j];
                                sw[j] = true;
                            }
                        }
                        acts[i] = policy(g, i, rwStyle[v]);
                        for (int j = 0; j < o.n; ++j) if (sw[j]) g.p[j] = saved[j];
                    }
                }
                g.step(acts);
                if (g.over) break;
            }
            // 用当前真实观察校正己方（和己方物件）
            g.t = t;
            for (int i = 0; i < o.n; ++i)
                if (allyOf(i)) g.p[i] = o.p[i];
            // 重建物件列表：敌方预测物件 + 己方当前物件
            Obj nobj[MAXOBJ];
            int nn = 0;
            for (int k = 0; k < g.no && nn < MAXOBJ; ++k)
                if (!allyOf((int)g.o[k].owner)) nobj[nn++] = g.o[k];
            for (const Obj& w : o.objs)
                if (allyOf((int)w.owner) && nn < MAXOBJ) nobj[nn++] = w;
            g.no = nn;
            for (int k = 0; k < nn; ++k) g.o[k] = nobj[k];
            // 粗略补上最后命中者（替身方向用）
            for (int i = 0; i < o.n; ++i) {
                if (g.p[i].st == S_HIT || g.p[i].st == S_AIRHIT || g.p[i].st == S_PULLED) {
                    int nb = g.nearest(i);
                    if (nb >= 0) g.lasthit[i] = nb;
                }
            }
            out[nout++] = g;
        }
        int slot = (int)(t % RING);
        predHistT[slot] = t;
        for (int v = 0; v < nout; ++v)
            for (int j = 0; j < o.n; ++j)
                if (!isAlly(o, j)) predHist[slot][v][j] = out[v].p[j];
    }

    // ------------------------------------------------------------ 行为策略（推演用）
    bool inLineAlly(const Game& g, int i, int dir, i64 reach, i64 ytol) const {
        const Player& P = g.p[i];
        for (int j = 0; j < g.n; ++j) {
            if (j == i || !g.alive(j) || !allyOf(j)) continue;
            const Player& A = g.p[j];
            i64 dxj = (A.x - P.x) * dir;
            if (dxj > 0 && dxj < reach && iabs(A.y - P.y) < ytol) return true;
        }
        return false;
    }

    // 场上敌方飞行道具是否马上打到 i
    int waveThreat(const Game& g, int i, i64& srcx, bool& blockable) const {
        const Player& P = g.p[i];
        int best = 99; srcx = P.x; blockable = true;
        for (int k = 0; k < g.no; ++k) {
            const Obj& w = g.o[k];
            if (!g.alive((int)w.owner) || allyOf((int)w.owner)) {
                if (w.kind != O_WAVE && w.kind != O_BEAM) continue;
            }
            if (w.kind == O_WAVE && !allyOf((int)w.owner)) {
                if ((w.vx > 0 && w.x > P.x + 400) || (w.vx < 0 && w.x < P.x - 400)) continue;
                i64 yc = P.y + 1000;
                if (iabs(w.y - yc) > 1700) continue;
                i64 dist = iabs(w.x - P.x);
                i64 f = (i64)(dist / imax(1, iabs(w.vx))) + 1;
                // 来源方向
                i64 sx = w.vx > 0 ? w.x - 1000 : w.x + 1000;
                if (f < best) { best = (int)f; srcx = sx; blockable = true; }
            }
            if (w.kind == O_BEAM && !allyOf((int)w.owner)) {
                i64 dirb = w.vx > 0 ? 1 : -1;
                if ((P.x - w.x) * dirb < -100 && (P.x - w.x) * dirb < iabs(w.arg - w.x) + 100) {
                    if (P.y < w.y + 900 && P.y + g.cf.body_h > w.y - 900) {
                        if (best > 1) { best = 1; srcx = w.x; blockable = false; }
                    }
                }
            }
        }
        return best;
    }

    Action policy(const Game& g, int i, int style) const {
        Action a;
        const Player& P = g.p[i];
        if (P.st == S_KO || P.hp <= 0 || g.over) return a;
        const Config& cf = g.cf;
        int foe = g.nearest(i);
        if (g.cf.mode == 1) {
            // 混战：优先打离得近且血少 / 处于硬直的目标，便于抢击杀
            i64 best = 0;
            for (int j = 0; j < g.n; ++j) {
                if (j == i || !g.alive(j) || allyOf(j)) continue;
                const Player& Q = g.p[j];
                i64 sc = iabs(Q.x - P.x) + iabs(Q.y - P.y) + Q.hp / 2;
                if (Q.st == S_HIT || Q.st == S_AIRHIT || Q.st == S_LAND || Q.st == S_BREAK || Q.st == S_GSTUN) sc -= 350;
                if (foe < 0 || sc < best) { best = sc; foe = j; }
            }
        }
        if (foe < 0) return a;
        const Player& E = g.p[foe];
        i64 dir = E.x >= P.x ? 1 : -1;
        i64 dx = E.x - P.x, adx = iabs(dx);
        i64 dy = E.y - P.y, ady = iabs(dy);
        a.face = dir;
        bool ground = P.plat >= -1;
        auto reachOf = [&](int m) { return cf.mv[m].x1 + cf.half_w; };

        // 被动假设：不主动出新招，只延续观察到的移动方向
        if (style == 3) {
            if (P.st == S_IDLE || P.st == S_GUARD) {
                if (P.st == S_GUARD) { a.act = A_GUARD; return a; }
                a.mx = iclamp(P.aux, -1, 1);
                if (P.plat >= 0 && P.aux == 0 && P.vx == 0) { a.mx = 0; }
                a.face = 0;
            }
            return a;
        }

        // 替身（只在致命或被锁链拉时用）
        if ((P.st == S_HIT || P.st == S_AIRHIT || P.st == S_PULLED) && !P.kd && P.en >= cf.en_bar && P.combo >= 1) {
            if (P.st == S_PULLED || P.hp <= 240 || (P.combo >= 4 && P.hp <= 420)) {
                a.act = A_BURST;
                return a;
            }
        }
        // 连段确认 / 取消
        if (g.can_cancel(P)) {
            int m = attack_move(P.st);
            if (P.hit == 1) {
                bool useSuper = P.en >= 3 * cf.en_bar && (E.hp <= 430 || style == 1 || P.hp < 260)
                                && !g.invul(E);
                if (m == M_L1) {
                    if (useSuper) { a.act = A_SUPER; return a; }
                    a.act = A_LIGHT; return a;
                }
                if (m == M_L2) {
                    if (useSuper) { a.act = A_SUPER; return a; }
                    a.act = A_HEAVY; return a;
                }
                if (m == M_AIRL) { a.act = A_HEAVY; return a; }
                if (useSuper) { a.act = A_SUPER; return a; }
            }
            return a;
        }
        if (P.st != S_IDLE && P.st != S_GUARD) return a;

        // 敌人架势
        int est = g.stance(E);
        if (est == 2) {
            a.mx = -dir;
            if (P.plat >= 0 && adx < 2500) a.my = (style == 1 ? 0 : 0);
            return a;
        }
        if (est == 1) {
            if (adx <= 1050 && iabs(dy) <= 300 && ground && !inLineAlly(g, i, dir, 1100, 700)) {
                a.act = A_THROW;
                return a;
            }
            i64 rem = E.len > 0 ? E.len - E.f : 0;
            if (rem < 5 && adx <= 1250 && iabs(dy) <= 400) { a.act = A_LIGHT; return a; }
            if (adx > 1500) a.mx = dir;
            else if (adx < 900) a.mx = -dir;
            return a;
        }

        // 敌人无敌（倒地 / 起身）
        if (g.invul(E)) {
            if (E.st == S_DOWN || E.st == S_GETUP) {
                if (adx > 1250) a.mx = dir;
                else if (adx < 750) a.mx = -dir;
                if (ady > 900 && ground) { a.mx = dir; a.my = 1; }
                return a;
            }
            if (E.st == S_THROWN || E.st == S_THROWING) { a.mx = 0; return a; }
        }

        // 敌方大招生效中的躲避
        if (E.st == S_SUPER && E.skill == K_BLINK && E.f <= 10 && iabs(E.x - P.x) <= 7300) {
            if (P.dcd == 0 && ground && adx < 6000) { a.act = A_DASH; a.mx = -dir; return a; }
            a.mx = -dir;
            a.face = dir;
            return a;
        }
        if (E.st == S_SUPER && E.skill == K_WAVE && E.f <= 10) {
            bool inBeamSide = sign(P.x - E.x) == E.face || P.x == E.x;
            if (inBeamSide && iabs(P.y - E.y) < 1800) {
                if (ground) { a.my = 1; a.mx = -E.face; return a; }
            }
        }
        if (E.st == S_SUPER && E.skill == K_RUSH && E.f >= 7 && E.f <= 20) {
            if (P.dcd == 0 && ground && adx < 8000) { a.act = A_DASH; a.mx = (P.x < E.x ? 1 : -1); return a; }
            if (ground) { a.my = 1; a.mx = -dir; return a; }
        }
        if (E.st == S_SUPER && E.skill == K_CHAIN && E.f >= 6 && E.f <= 20 && adx < 12000) {
            if (P.dcd == 0 && ground) { a.act = A_DASH; a.mx = dir; return a; }
            if (ground) { a.my = 1; return a; }
        }
        if (E.st == S_SUPER && E.skill == K_MINE && E.f >= 8 && E.f <= 26) {
            bool inFront = sign(P.x - E.x) == E.face || P.x == E.x;
            if (inFront && iabs(P.y - E.y) < 600) {
                if (adx < 700) { a.mx = -dir; a.my = (ground ? 1 : 0); return a; }
                if (ground) { a.my = 1; a.mx = -dir; return a; }
            }
        }

        // 飞行道具威胁
        i64 wsrc = P.x; bool wblock = true;
        int wt = waveThreat(g, i, wsrc, wblock);
        if (wt <= 4) {
            if (wblock) {
                i64 srcside = sign(wsrc - P.x);
                if (ground) {
                    if (P.gd > 180 || P.hp < 100) { a.act = A_GUARD; a.face = srcside ? (i64)srcside : dir; return a; }
                }
                if (P.dcd == 0 && ground) { a.act = A_DASH; a.mx = -sign(wsrc - P.x); return a; }
            } else {
                if (ground) { a.my = 1; a.mx = -dir; return a; }
            }
        }

        // 地雷规避
        if (ground) {
            for (int k = 0; k < g.no; ++k) {
                const Obj& w = g.o[k];
                if (w.kind != O_MINE || allyOf((int)w.owner) || !w.arg) continue;
                if (iabs(w.y - P.y) < 450 && iabs(w.x - P.x) < 850) {
                    // 往远离雷的方向走或跳过去
                    int away = w.x >= P.x ? -1 : 1;
                    if (P.plat >= 0 && away == -dir) { a.my = -1; return a; }
                    if (adx > 1100) { a.my = 1; a.mx = dir; return a; }
                    a.mx = away;
                    return a;
                }
            }
        }

        // 确认近身威胁
        int hit_in = 99;
        bool hit_blockable = true;
        bool hit_matters = false;
        bool threat_now = false;
        if (is_attack(E.st)) {
            int m = attack_move(E.st);
            if (m >= 0) {
                const MoveData& md = cf.mv[m];
                if (E.f <= md.s + md.a) {
                    hit_in = E.f <= md.s ? (int)(md.s + 1 - E.f) : 0;
                    i64 reachx = md.x1 + cf.half_w + 300;
                    if (E.f <= md.s) reachx += 220 * hit_in;
                    bool vert = (E.y + md.y0 <= P.y + cf.body_h + 100) && (E.y + md.y1 >= P.y - 100);
                    bool facing = (sign(P.x - E.x) == E.face) || iabs(P.x - E.x) < 300;
                    if (facing && vert && adx <= reachx) {
                        hit_matters = true; hit_blockable = true;
                        if (E.f > md.s) threat_now = true;
                    }
                }
            }
        }
        if (E.st == S_THROW && E.f <= cf.mv[M_THROW].s + 1) {
            if (adx <= cf.mv[M_THROW].x1 + 150 && ady <= 350 && ground) {
                hit_in = (int)imax(0, cf.mv[M_THROW].s + 1 - E.f);
                hit_matters = true; hit_blockable = false;
            }
        }
        if (E.st == S_SKILL && E.skill == K_RUSH) {
            const MoveData& md = cf.mv[M_RUSH];
            if (E.f <= md.s + md.a && adx <= 7200 && ady <= 1200) {
                hit_in = E.f <= md.s ? (int)(md.s + 1 - E.f) : 0;
                hit_matters = true; hit_blockable = true;
            }
        }
        if (E.st == S_SKILL && E.skill == K_CHAIN) {
            const MoveData& md = cf.mv[M_CHAIN];
            if (E.f <= md.s + md.a && (sign(P.x - E.x) == E.face || adx < 400) && ady <= 1900) {
                i64 travel = imax(0, adx - 600);
                i64 fr = E.f <= md.s ? (md.s + 1 - E.f) : 0;
                hit_in = (int)(fr + travel / imax(1, md.v));
                hit_matters = true; hit_blockable = false;
            }
        }
        if (E.st == S_SKILL && E.skill == K_BLINK && E.f <= 6 && adx + ady <= 7200) {
            // 瞬身绕背：不挡，等它出现
        }
        if (hit_matters && hit_in <= 8) {
            if (!hit_blockable) {
                if (E.st == S_THROW) {
                    if (adx <= 1250 && iabs(dy) <= 400 && E.f <= 5 && !inLineAlly(g, i, dir, 1300, 600)) {
                        a.act = A_LIGHT;
                        return a;
                    }
                    if (ground && P.dcd == 0) { a.act = A_DASH; a.mx = -dir; return a; }
                    a.mx = -dir;
                    return a;
                }
                if (E.st == S_SKILL && E.skill == K_CHAIN) {
                    if (E.f <= 5 && adx <= 1250 && iabs(dy) <= 500 && !inLineAlly(g, i, dir, 1300, 700)) {
                        a.act = A_LIGHT;
                        return a;
                    }
                    if (ground && P.dcd == 0) { a.act = A_DASH; a.mx = dir; return a; }
                    if (ground) { a.my = 1; return a; }
                    a.mx = -dir;
                    return a;
                }
            } else {
                // 慢招且距离近：抢招；否则防
                if (hit_in >= 5 && adx <= reachOf(M_L1) + 100 && iabs(dy) <= 500 && !inLineAlly(g, i, dir, 1300, 700)) {
                    a.act = A_LIGHT;
                    return a;
                }
                if (style == 1 && hit_in >= 4 && adx <= reachOf(M_L1) + 250 && iabs(dy) <= 500) {
                    a.act = A_LIGHT;
                    return a;
                }
                if (ground && (P.gd > 120 || P.hp < 80)) {
                    a.act = A_GUARD;
                    return a;
                }
                if (ground && P.dcd == 0) { a.act = A_DASH; a.mx = -dir; return a; }
                if (ground) { a.my = 1; a.mx = -dir; return a; }
            }
        }

        // 敌方硬直 / 破防 / 落地 / 收招：抓机会
        bool e_stunned = (E.st == S_HIT || E.st == S_AIRHIT || E.st == S_LAND || E.st == S_BREAK ||
                          E.st == S_GSTUN || E.st == S_THROWN || E.st == S_THROW || E.st == S_THROWING);
        if (E.st == S_DASH) {
            // 冲刺收招
            if (adx <= 1300 && ady < 500 && ground && !inLineAlly(g, i, dir, 1300, 700)) {
                a.act = A_LIGHT; return a;
            }
        }
        if (e_stunned && !g.invul(E)) {
            if (ground && ady <= 800) {
                if (adx <= reachOf(M_L1) && !inLineAlly(g, i, dir, reachOf(M_L1) + 50, 1100)) {
                    a.act = A_LIGHT; return a;
                }
                if (adx <= reachOf(M_HEAVY) && E.st != S_AIRHIT && !inLineAlly(g, i, dir, reachOf(M_HEAVY) + 50, 1100)) {
                    a.act = A_HEAVY; return a;
                }
                if (adx > 1250) {
                    if (P.dcd == 0 && adx > 1900) { a.act = A_DASH; a.mx = dir; return a; }
                    a.mx = dir; return a;
                }
            } else if (!ground && adx <= 1100 && ady <= 900) {
                a.act = A_LIGHT; return a;
            }
        }
        // 对空：敌人跳过来
        if (ground && !g.invul(E) && E.y > P.y + 350 && E.y - P.y < 2700 && adx <= 1200 && dy > 0) {
            if (!inLineAlly(g, i, dir, 1500, 2500)) {
                a.act = A_HEAVY; a.my = 1; a.mx = 0;
                return a;
            }
        }

        // 距离/平台机动
        if (dy > 900) {
            if (ground) {
                if (dy <= 5200) {
                    a.my = 1;
                    a.mx = adx > 250 ? dir : 0;
                    return a;
                }
                // 找可达的更高平台
                const Map& Mp = g.M();
                i64 besty = P.y, bestx = P.x, bestd = 1e18;
                for (const Plat& q : Mp.plats) {
                    if (q.y <= P.y + 600 || q.y > P.y + 5200) continue;
                    i64 nx = iclamp(E.x, q.x0 + 400, q.x1 - 400);
                    i64 hd = iabs(nx - P.x);
                    if (hd > 6800) continue;
                    i64 sc = iabs(E.y - q.y) * 2 + hd;
                    if (sc < bestd) { bestd = sc; besty = q.y; bestx = nx; }
                }
                a.mx = sign(bestx - P.x);
                a.my = 1;
                return a;
            } else {
                a.mx = dir;
                if (P.vy < 100 && dy > 500 && P.jumps == 0 && P.jt >= cf.jump2_gap) a.my = 1;
                return a;
            }
        }
        if (dy < -700) {
            if (ground) {
                if (P.plat >= 0) {
                    a.my = -1;
                    a.mx = adx > 600 ? dir : 0;
                    return a;
                }
            } else {
                a.mx = dir;
                return a;
            }
        }
        // 同一高度但在不同平台且中间有缺口：跳过去 / 落下
        if (ground && P.plat >= 0 && E.plat != P.plat && ady <= 700) {
            const Plat& q = g.M().plats[P.plat];
            bool outside = (E.x < q.x0 || E.x > q.x1);
            if (outside) {
                if (E.y >= P.y - 300) { a.my = 1; a.mx = dir; return a; }
                else { a.my = -1; a.mx = dir; return a; }
            }
        }

        // --- 同层战斗 ---
        if (style == 4 && ground && ady <= 500 && adx > 700 && adx < 4500 && !g.invul(E) &&
            (E.st == S_IDLE || E.st == S_GUARD || E.st == S_LAND || E.st == S_HIT || E.st == S_GSTUN)) {
            a.my = 1; a.mx = dir; return a;
        }
        bool guard_ally = inLineAlly(g, i, dir, 1500, 1200);
        if (g.guarding(E) && adx <= cf.mv[M_THROW].x1 - 20 && ady <= 350 && ground && !inLineAlly(g, i, dir, 1100, 700)) {
            a.act = A_THROW;
            return a;
        }
        if (g.guarding(E) && E.st == S_GSTUN) {
            if (adx <= reachOf(M_L1) && ground && !inLineAlly(g, i, dir, reachOf(M_L1) + 50, 700)) { a.act = A_LIGHT; return a; }
        }

        // 技能与能量
        bool noAllyLine = !inLineAlly(g, i, dir, 9000, 1500);
        bool noAllyClose = !inLineAlly(g, i, dir, 1800, 1300);
        if (P.en >= 3 * cf.en_bar) {
            if (P.skill == K_BLINK && E.hp > 0 && !g.invul(E) && adx <= 6500 && ady <= 2600 && E.st != S_KO &&
                !(E.st == S_SUPER && E.f <= cf.mv[M_XBLINK].s)) {
                bool ok = (e_stunned || E.hp <= 420 || (style != 2 && adx <= 4200));
                if (ok) { a.act = A_SUPER; return a; }
            } else if (P.skill == K_WAVE && !g.invul(E) && ady <= 600 && adx <= 9000 && (sign(E.x-P.x)==dir) && noAllyLine) {
                bool ok = (e_stunned || E.hp <= 450 || (style != 2 && adx <= 5500));
                if (ok) { a.act = A_SUPER; return a; }
            } else if (P.skill == K_RUSH && !g.invul(E) && adx >= 900 && adx <= 9000 && ady <= 800) {
                bool ok = (e_stunned || E.hp <= 480 || style != 2);
                if (ok) { a.act = A_SUPER; return a; }
            } else if (P.skill == K_CHAIN && !g.invul(E) && adx >= 700 && adx <= 11500 && ady <= 1400) {
                if (noAllyLine || e_stunned) { a.act = A_SUPER; return a; }
            } else if (P.skill == K_MINE && adx <= 8000 && ady <= 600 && ground) {
                if (!g.invul(E) && seedMix(g.t, i) < 6) { a.act = A_SUPER; return a; }
            } else if (P.skill == K_COUNTER && adx <= 1000 && ady <= 500 && ground && !g.invul(E)) {
                a.act = A_SUPER; return a;
            }
        }
        if (P.en >= cf.en_bar && P.scd == 0 && !g.invul(E)) {
            if (P.skill == K_BLINK && adx + ady <= 6800 && E.st != S_SUPER &&
                (g.guarding(E) || e_stunned || (P.en >= 2 * cf.en_bar && adx > 1800))) {
                if (ady < 1400) { a.act = A_SKILL; return a; }
            } else if (P.skill == K_WAVE && ady <= 600 && adx >= 1800 && adx <= 7000 && noAllyLine && !g.guarding(E)) {
                if (style != 2 || adx < 4500) { a.act = A_SKILL; return a; }
            } else if (P.skill == K_RUSH && adx >= 1800 && adx <= 6500 && ady <= 700 && !g.guarding(E) && noAllyClose) {
                a.act = A_SKILL; return a;
            } else if (P.skill == K_CHAIN && adx >= 1400 && adx <= 9500 && ady <= 1100 && noAllyLine) {
                a.act = A_SKILL; return a;
            } else if (P.skill == K_MINE && adx <= 6000 && ground && ady <= 500 && style != 2) {
                if (seedMix(g.t, i) < 3) { a.act = A_SKILL; return a; }
            } else if (P.skill == K_COUNTER && adx <= 1200 && ady <= 500 && ground) {
                if (hit_matters || seedMix(g.t, i) < 3) { a.act = A_SKILL; return a; }
            }
        }

        // 近身
        i64 reachL1 = reachOf(M_L1), reachHeavy = reachOf(M_HEAVY);
        if (ground && ady <= 700) {
            if (adx <= reachL1) {
                if (E.st == S_IDLE || E.st == S_GUARD) {
                    u64 r = seedMix(g.t + (u64)i * 7 + (u64)style * 13, 9);
                    if (style == 2 && r % 10 < 7) { a.act = A_GUARD; a.face = dir; return a; }
                    if (noAllyClose) { a.act = A_LIGHT; return a; }
                }
                if (!noAllyClose) {
                    a.mx = -dir;
                    if (P.plat >= 0) a.my = -1;
                    return a;
                }
                a.act = A_LIGHT;
                return a;
            }
            if (adx <= reachHeavy) {
                if (E.st == S_IDLE || E.st == S_GUARD) {
                    if (P.dcd == 0 && !inLineAlly(g, i, dir, 1300, 700)) { a.act = A_DASH; a.mx = dir; return a; }
                    a.mx = dir; return a;
                }
            }
        }
        // 空中近身
        if (!ground && adx <= 1000 && ady <= 900) {
            if (E.y < P.y - 100 && P.vy < 0) { a.act = A_HEAVY; a.my = -1; return a; }
            a.act = A_LIGHT;
            return a;
        }

        // 接近
        if (adx > 1200) {
            bool e_threat_move = (hit_matters && hit_in <= 10) || threat_now;
            if (P.dcd == 0 && ground && adx > (style == 1 ? 1800 : 2200) && adx < 4800 && style != 2 && ady < 600 && !e_threat_move) {
                a.act = A_DASH; a.mx = dir; return a;
            }
            if (!ground) {
                if (P.vy < 100 && dy > 400 && P.jumps == 0 && P.jt >= cf.jump2_gap) a.my = 1;
                a.mx = dir;
                return a;
            }
            if (style == 2 && adx < 2400) {
                // 防守型：拉开距离，间歇举防
                if (seedMix(g.t, (u64)i) % 10 < 6) { a.act = A_GUARD; a.face = dir; return a; }
                a.mx = -dir; return a;
            }
            if (style == 1 && adx < 3200 && P.dcd > 0) {
                // 进攻型：偶尔跳入
                if (seedMix(g.t, (u64)i + 3) % 10 < 3 && ady < 400) { a.my = 1; a.mx = dir; return a; }
            }
            a.mx = dir;
            return a;
        }
        // 贴脸但状态不明：轻攻击/防
        if (style == 2) { a.act = A_GUARD; a.face = dir; return a; }
        if (ground && !inLineAlly(g, i, dir, reachOf(M_L1) + 50, 700)) { a.act = A_LIGHT; return a; }
        a.mx = -dir;
        return a;
    }

    static u64 seedMix(u64 x, u64 y) {
        x += 0x9e3779b97f4a7c15ULL + (y << 6) + (y >> 2);
        x ^= x >> 30; x *= 0xbf58476d1ce4e5b9ULL; x ^= x >> 27; x *= 0x94d049bb133111ebULL; x ^= x >> 31;
        return x;
    }

    // ------------------------------------------------------------ 局面评估
    double terminalScore(const Game& g, int seat) const {
        if (!g.over) return 0;
        if (mode == 0) {
            if (g.winner == seat) return 1000000.0;
            if (g.winner == -1) return 0.0;
            return -1000000.0;
        } else if (mode == 2) {
            int w = g.winner_team;
            if (w == (int)myTeam) return 1000000.0;
            if (w == -1) return 0.0;
            return -1000000.0;
        } else {
            if (g.winner == seat) return 1000000.0;
            if (!g.alive(seat)) return -1000000.0;
            if (g.alive(seat) && g.reason == 2) {
                // 时间到，按存活与血量近似
                return 200000.0 + (double)g.p[seat].hp;
            }
            return 0.0;
        }
    }

    double evaluate(const Game& g, int seat) const {
        const Config& cf = g.cf;
        double s = 0;
        if (g.over) return terminalScore(g, seat);
        const Player& me = g.p[seat];
        bool meAlive = g.alive(seat);
        if (!meAlive) return -1000000.0;
        if (mode == 0) {
            int foe = -1;
            for (int j = 0; j < g.n; ++j) if (j != seat && g.alive(j)) foe = j;
            double my = (double)me.hp * 2.2 + (double)me.en * 0.12 + (double)me.gd * 0.015;
            double en = 0;
            if (foe >= 0) {
                const Player& E = g.p[foe];
                en = (double)E.hp * 2.2 + (double)E.en * 0.12 + (double)E.gd * 0.015;
                if (g.invul(me) && g.invul(E)) { }
            } else return 1000000.0;
            s = my - en;
            // 略微偏好占据中间、避免角落
            i64 w = g.M().w;
            s += (1.0 - (double)iabs(me.x * 2 - w) / (double)w) * 20.0;
            return s;
        }
        if (mode == 1) {
            double my = 2500.0 + (double)me.hp * 3.6 + (double)me.en * 0.08;
            double enemyVal = 0;
            for (int j = 0; j < g.n; ++j) {
                if (j == seat) continue;
                if (!g.alive(j)) continue;
                const Player& E = g.p[j];
                enemyVal += 1600.0 + (double)E.hp * 1.35 + (double)E.en * 0.02;
            }
            s = my - enemyVal;
            return s;
        }
        // mode 2 team
        double mine = 0, theirs = 0;
        for (int j = 0; j < g.n; ++j) {
            if (allyOf(j)) {
                if (g.alive(j)) mine += (double)g.p[j].hp * 2.6 + (double)g.p[j].en * 0.10;
                else mine -= 2500.0;
            } else {
                if (g.alive(j)) theirs += (double)g.p[j].hp * 2.0 + (double)g.p[j].en * 0.01;
                else theirs -= 1200.0; // 敌人倒下相当于降低敌方价值
            }
        }
        s = mine - theirs;
        return s;
    }

    // 推演一个候选动作
    double evalCandidate(const Game& g0, int seat, const Action& candA, int style, int viewDelay, int horizon) const {
        Game g = g0;
        if (g.over) return terminalScore(g, seat);
        const Config& cf = g.cf;
        i64 hp0[MAXP]; bool al0[MAXP];
        for (int i = 0; i < g.n; ++i) { hp0[i] = g.p[i].hp; al0[i] = g.alive(i); }
        double bonus = 0;
        const i64 tNow = g.t;
        const i64 ttNow = imax(0, tNow - cf.delay);
        Player roll[16][MAXP];
        for (int j = 0; j < g.n; ++j) roll[tNow & 15][j] = g.p[j];
        auto getDelayed = [&](i64 ct, int j, Player& out) -> bool {
            i64 s = imax(0, ct - viewDelay);
            if (s < tNow) {
                const Hist& H = hist[s % RING];
                if (H.t != s) return false;
                if (allyOf(j) || s <= ttNow) { out = H.p[j]; return true; }
                return false;
            }
            out = roll[s & 15][j];
            return true;
        };
        for (int k = 0; k < horizon && !g.over; ++k) {
            if (g.p[seat].st == S_KO || g.p[seat].hp <= 0) break;
            const i64 ct = tNow + k;
            Action acts[MAXP];
            for (int i = 0; i < g.n; ++i) {
                if (!g.alive(i)) continue;
                if (i == seat && k == 0) { acts[i] = candA; continue; }
                if (allyOf(i)) { acts[i] = policy(g, i, style); continue; }
                Player saved[MAXP];
                bool sw[MAXP] = {};
                for (int j = 0; j < g.n; ++j) {
                    if (j != i && team(cf, j) != team(cf, i)) {
                        saved[j] = g.p[j];
                        Player dp;
                        if (getDelayed(ct, j, dp)) g.p[j] = dp;
                        sw[j] = true;
                    }
                }
                acts[i] = policy(g, i, style);
                for (int j = 0; j < g.n; ++j) if (sw[j]) g.p[j] = saved[j];
            }
            g.step(acts);
            for (int j = 0; j < g.n; ++j) roll[(ct + 1) & 15][j] = g.p[j];
            // 击杀 / 队友阵亡事件奖励
            for (int i = 0; i < g.n; ++i) {
                if (al0[i] && (!g.alive(i) || g.p[i].hp <= 0)) {
                    al0[i] = false;
                    if (i == seat) {
                        bonus -= 800000.0;
                    } else if (allyOf(i)) {
                        bonus -= 2500.0;
                    } else {
                        if (mode == 1) bonus += (g.killer[i] == seat ? 2800.0 : 900.0);
                        else bonus += 900.0;
                    }
                }
            }
            // 离墙太近的小惩罚（避免被夹角落）
        }
        double sc = g.over ? terminalScore(g, seat) : evaluate(g, seat);
        return sc + bonus;
    }

    // ------------------------------------------------------------ 主决策
    Action decide(const Obs& o) {
        auto tstart = std::chrono::steady_clock::now();
        recordNow(o);
        updateModelErr(o);

        Game pred[6];
        int np = 0;
        buildPredictions(o, pred, np);

        const Config& cf = info().cf;
        const Player& me = o.me();
        int faceMain = 1;
        int foePred = pred[0].nearest(mySeat);
        if (foePred >= 0) faceMain = pred[0].p[foePred].x >= me.x ? 1 : -1;
        else {
            int fo = o.nearest();
            if (fo >= 0) faceMain = o.p[fo].x >= me.x ? 1 : -1;
        }

        Action cands[40];
        int nc = 0;
        auto add = [&](i64 mx, i64 my, i64 act, i64 face) {
            Action a;
            a.mx = mx; a.my = my; a.act = act; a.face = face;
            for (int k = 0; k < nc; ++k)
                if (cands[k].mx == a.mx && cands[k].my == a.my && cands[k].act == a.act && cands[k].face == a.face)
                    return;
            if (nc < 40) cands[nc++] = a;
        };
        // 先放策略给出的动作（各预测局面）
        for (int v = 0; v < np; ++v) {
            Action pa = policy(pred[v], mySeat, 0);
            add(pa.mx, pa.my, pa.act, pa.face);
        }
        // 通用候选
        add(0, 0, A_NONE, faceMain);
        add(faceMain, 0, A_NONE, faceMain);
        add(-faceMain, 0, A_NONE, faceMain);
        add(faceMain, 1, A_NONE, faceMain);
        add(0, 1, A_NONE, faceMain);
        add(-faceMain, 1, A_NONE, faceMain);
        add(0, -1, A_NONE, faceMain);
        add(faceMain, -1, A_NONE, faceMain);
        add(0, 0, A_GUARD, faceMain);
        add(faceMain, 0, A_GUARD, faceMain);
        add(0, 0, A_LIGHT, faceMain);
        add(faceMain, 0, A_LIGHT, faceMain);
        add(0, 0, A_HEAVY, faceMain);
        add(0, 1, A_HEAVY, faceMain);
        add(0, -1, A_HEAVY, faceMain);
        // 投技只在预测对手防御 / 破绽时使用
        {
            int throwVotes = 0;
            for (int v = 0; v < np; ++v) {
                int fe = pred[v].nearest(mySeat);
                if (fe < 0) continue;
                const Player& E = pred[v].p[fe];
                i64 dd = iabs(E.x - me.x);
                if (dd <= cf.mv[M_THROW].x1 - 30 && iabs(E.y - me.y) <= 250 &&
                    (E.st == S_GUARD || E.st == S_BREAK || pred[v].stance(E) != 0 || E.st == S_LAND))
                    ++throwVotes;
            }
            if (throwVotes * 2 >= np) {
                add(0, 0, A_THROW, faceMain);
                add(faceMain, 0, A_THROW, faceMain);
            }
        }
        add(faceMain, 0, A_DASH, faceMain);
        add(-faceMain, 0, A_DASH, faceMain);
        add(0, 0, A_DASH, faceMain);
        add(0, 0, A_SKILL, faceMain);
        add(faceMain, 0, A_SKILL, faceMain);
        add(0, 0, A_SUPER, faceMain);
        add(faceMain, 0, A_SUPER, faceMain);
        add(0, 0, A_BURST, faceMain);
        // 若面向可能不同，给攻击加上另一面
        if (me.face != faceMain) {
            add(0, 0, A_LIGHT, me.face);
            add(0, 0, A_GUARD, me.face);
            add(0, 0, A_SKILL, me.face);
            add(0, 0, A_THROW, me.face);
        }
        // 敌人位置可能和观察不同，也加反向
        add(0, 0, A_LIGHT, -faceMain);
        add(0, 0, A_GUARD, -faceMain);
        add(-faceMain, 0, A_NONE, -faceMain);

        int horizon = (o.n <= 2 ? 36 : (o.n <= 4 ? 26 : 18));
        double bestScore = -1e18;
        Action best = cands[0];
        const double budget_ms = (o.n <= 2 ? 5.4 : (o.n <= 4 ? 4.4 : 3.0));
        double wsum = 0;
        for (int v = 0; v < np; ++v) wsum += 1.0 / (900.0 + modelErr[v]);
        for (int ci = 0; ci < nc; ++ci) {
            double total = 0;
            for (int v = 0; v < np; ++v) {
                double w = 1.0 / (900.0 + modelErr[v]);
                total += w * evalCandidate(pred[v], mySeat, cands[ci], predStyle[v], predViewDelay[v], horizon);
            }
            total /= wsum;
            if (total > bestScore) { bestScore = total; best = cands[ci]; }
            if (ci >= 1) {
                double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tstart).count();
                if (ms > budget_ms) break;
            }
        }

        // 记录自己的动作（供 6 步后重建）
        myActs[o.t % RING] = best;

        // 组队消息
        if (o.grouped) {
            int tg = o.nearest();
            if (tg >= 0) {
                const Player& E = o.p[tg];
                if (me.hp < cf.hp / 3) best.msg = Message{2, 0, tg};
                else if (iabs(E.x - me.x) < 1600) best.msg = Message{1, 0, tg};
                else {
                    int side = E.x > me.x ? 1 : -1;
                    best.msg = Message{3, -side, tg};
                }
            }
        }

        // 台词
        if (o.t == 0) {
            best.say = "今天，我要打十个";
            best.last_words = "山不转水转";
            best.victory = "承让了，诸位";
        }
        return best;
    }
};

FIGHT_MAIN(Bot)
