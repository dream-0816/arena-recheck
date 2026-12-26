// 武林大会参赛程序 —— 「锁云」
// 核心：6 步反应延迟下的信念推演 + 引擎级短程搜索。
// 1) 记录自己和队友的完整状态与动作，把敌人 6 步前的观察重建为 6 步前的完整局面；
// 2) 枚举敌人在这 6 步里可能采取的行动脚本，用自己当前的真实状态做一致性筛选；
// 3) 从每个预测出的当前局面出发，用同一套引擎推演候选动作（对手和队友按 6 步延迟观察行动），
//    按血量、能量、击倒、位置、击杀分等评估，选最好的一步。
#include "fight.hpp"
#include <chrono>

using namespace fight;

struct Bot {
    GameInfo G;

    // 历史：保留最近若干步自己/队友的当前状态与自己的动作
    struct SnapH {
        Player p[MAXP];
        Obj objs[MAXOBJ];
        int no = 0;
        i64 t = 0;
    };
    SnapH hist[64];
    Action acth[64];
    bool hact[64] = {};

    using Clk = std::chrono::steady_clock;
    Clk::time_point t_start;

    int choose_skill(const GameInfo& gi) {
        // 一对一与个人混战：锁链（远程不可防抓取，抓到即免费连段）；
        // 组队 / Boss 战：气功波（大招光束可同时打击多人，更利混战与守点）。
        return gi.cf.mode == 2 ? K_WAVE : K_CHAIN;
    }

    void init(const GameInfo& gi) {
        G = gi;
        for (int i = 0; i < 64; ++i) {
            hact[i] = false;
            hist[i].no = 0;
        }
    }

    i64 elapsed_us() const {
        return (i64)std::chrono::duration_cast<std::chrono::microseconds>(Clk::now() - t_start).count();
    }

    void add_obj_safe(Game& g, const Obj& w) const {
        if (g.no < MAXOBJ) g.o[g.no++] = w;
    }

    void remember(const Obs& o) {
        int idx = (int)(o.t % 64);
        hist[idx].t = o.t;
        for (int j = 0; j < o.n; ++j) hist[idx].p[j] = o.p[j];
        hist[idx].no = 0;
        for (size_t k = 0; k < o.objs.size() && hist[idx].no < MAXOBJ; ++k)
            hist[idx].objs[hist[idx].no++] = o.objs[k];
    }

    Game build_base(const Obs& o, int tt) const {
        Game g;
        g.cf = G.cf;
        g.map = G.map;
        g.n = o.n;
        g.t = (i64)tt;
        g.over = false;
        g.winner = -1;
        g.winner_team = -1;
        g.no = 0;
        g.keep_hist = false;
        g.record = false;
        const int idx = tt % 64;
        for (int j = 0; j < o.n; ++j) {
            if (o.ally(j)) g.p[j] = hist[idx].p[j];
            else g.p[j] = o.p[j];
        }
        for (size_t k = 0; k < o.objs.size(); ++k) {
            const Obj& w = o.objs[k];
            if (!o.ally((int)w.owner)) add_obj_safe(g, w);
        }
        for (int k = 0; k < hist[idx].no; ++k) {
            const Obj& w = hist[idx].objs[k];
            if (o.ally((int)w.owner)) add_obj_safe(g, w);
        }
        return g;
    }

    void rebuild_ally_objs(Game& g, const Obs& o) const {
        Obj tmp[MAXOBJ];
        int cnt = 0;
        for (int k = 0; k < g.no && cnt < MAXOBJ; ++k)
            if (!o.ally((int)g.o[k].owner)) tmp[cnt++] = g.o[k];
        for (size_t k = 0; k < o.objs.size() && cnt < MAXOBJ; ++k)
            if (o.ally((int)o.objs[k].owner)) tmp[cnt++] = o.objs[k];
        g.no = cnt;
        for (int k = 0; k < cnt; ++k) g.o[k] = tmp[k];
    }

    const Player& V(const Game& g, int j, const Player* const* v) const {
        return v ? *v[j] : g.p[j];
    }

    int pick_target_v(const Game& g, int i, const Player* const* v) const {
        const Player& P = V(g, i, v);
        int b = -1;
        i64 bs = 0, bd = 0;
        for (int j = 0; j < g.n; ++j) {
            if (j == i) continue;
            if (team(g.cf, i) == team(g.cf, j)) continue;
            const Player& Q = V(g, j, v);
            if (Q.st == S_KO || Q.hp <= 0) continue;
            const i64 d = iabs(Q.x - P.x) + iabs(Q.y - P.y);
            i64 sc = d;
            if (g.cf.mode == 1 && Q.hp < 300) sc -= 1500;
            if (b < 0 || sc < bs || (sc == bs && d < bd)) {
                b = j;
                bs = sc;
                bd = d;
            }
        }
        return b;
    }

    bool ally_between_v(const Game& g, int i, i64 dir, i64 range, i64 ylo, i64 yhi,
                        const Player* const* v) const {
        const Player& P = V(g, i, v);
        for (int j = 0; j < g.n; ++j) {
            if (j == i) continue;
            if (team(g.cf, j) != team(g.cf, i)) continue;
            const Player& Q = V(g, j, v);
            if (Q.st == S_KO || Q.hp <= 0) continue;
            const i64 dx = (Q.x - P.x) * dir;
            if (dx >= 300 && dx <= range && Q.y <= P.y + yhi && Q.y + g.cf.body_h >= P.y + ylo)
                return true;
        }
        return false;
    }

    // 对手 / 通用局面策略
    Action base_policy(const Game& g, int i, const Player* const* v) const {
        Action a;
        const Player& P = V(g, i, v);
        if (P.st == S_KO || P.hp <= 0) return a;
        const int q = pick_target_v(g, i, v);
        if (q < 0) return a;
        const Player& Q = V(g, q, v);
        const Config& cf = g.cf;
        const i64 dir = Q.x >= P.x ? 1 : -1;
        const i64 dx = iabs(Q.x - P.x);
        const i64 dy = Q.y - P.y;
        const bool gr = P.plat >= -1;

        // 替身脱连
        if ((P.st == S_HIT || P.st == S_AIRHIT || P.st == S_PULLED) && !P.kd &&
            P.en >= cf.en_bar && P.combo >= 1 && P.hp > 0) {
            if (P.combo >= 2 || P.hp <= 320 || P.st == S_PULLED) {
                a.act = A_BURST;
                return a;
            }
        }

        // 连段确认
        if (g.can_cancel(P)) {
            if (P.hit == 1) {
                if (P.st == S_L1) {
                    a.act = A_LIGHT;
                    return a;
                }
                if (P.st == S_L2) {
                    if (P.en >= 3 * cf.en_bar && P.plat >= -1 && P.skill == K_WAVE) {
                        a.act = A_SUPER;
                        return a;
                    }
                    a.act = A_LIGHT;
                    return a;
                }
                if (P.st == S_AIRL) {
                    a.act = A_HEAVY;
                    return a;
                }
            }
            return a;
        }

        // 挑飞命中后可跳起追击
        if (P.st == S_UPPER && P.hit == 1 &&
            P.f > cf.mv[M_UPPER].s + cf.mv[M_UPPER].a && dy > 150) {
            a.my = 1;
            return a;
        }

        if (!(P.st == S_IDLE || P.st == S_GUARD)) return a;
        a.face = dir;

        // 空中
        if (!gr) {
            if (P.st == S_IDLE) {
                if (dy > 250 && P.jumps == 0 && P.jt >= cf.jump2_gap) {
                    a.my = 1;
                    a.mx = dir;
                    return a;
                }
                if (dx <= 900 && iabs(dy) <= 550) {
                    a.act = A_LIGHT;
                    return a;
                }
                if (dx <= 700 && dy < -700 && P.vy < 0) {
                    a.my = -1;
                    a.act = A_HEAVY;
                    return a;
                }
                a.mx = dir;
                return a;
            }
            return a;
        }

        // 地面大招：对手被限制住或残血时
        if (P.en >= 3 * cf.en_bar && P.skill == K_WAVE) {
            if (iabs(dy) < 500 && dx < 3200 && !g.invul(Q) &&
                (Q.st == S_GUARD || Q.st == S_GSTUN || Q.st == S_HIT || Q.st == S_LAND ||
                 Q.st == S_BREAK || Q.hp <= 280) &&
                !ally_between_v(g, i, dir, 8000, 200, 1700, v)) {
                a.act = A_SUPER;
                return a;
            }
        }

        // 对手在架势中：投或退
        if (g.stance(Q) != 0) {
            if (dx <= 1050 && iabs(dy) <= 300) {
                a.act = A_THROW;
                a.mx = dir;
                return a;
            }
            a.mx = -dir;
            return a;
        }

        // 对手正在出招：按招数性质回应
        const bool qatk = is_attack(Q.st) || Q.st == S_SKILL || Q.st == S_SUPER;
        if (qatk && dx <= 1700 && iabs(dy) < 900) {
            if (Q.st == S_THROW) {
                if (dx <= 1300 && !g.invul(Q)) {
                    a.act = A_LIGHT;
                    return a;
                }
            } else if (Q.st == S_SUPER && Q.skill == K_WAVE) {
                a.my = 1;
                a.mx = dir;
                return a;
            } else if (Q.st == S_SUPER) {
                a.mx = -dir;
                return a;
            } else if (is_attack(Q.st)) {
                a.act = A_GUARD;
                return a;
            } else if (Q.st == S_SKILL) {
                a.act = A_GUARD;
                return a;
            }
        }

        // 上下层移动
        if (dy > 800) {
            if (dx < 3500) {
                a.my = 1;
                a.mx = dir;
            } else {
                a.mx = dir;
            }
            return a;
        }
        if (dy < -700 && P.plat >= 0) {
            a.my = -1;
            return a;
        }

        // 已经防住时，面对同层虎视眈眈的对手先稳住防御（喂招、骗投由搜索去打破）
        if (P.st == S_GUARD && P.gd > 250 && dx <= 1500 && iabs(dy) <= 650 && Q.st == S_IDLE) {
            a.act = A_GUARD;
            return a;
        }

        // 同层近身
        if (iabs(dy) <= 650) {
            if (Q.st == S_DOWN || Q.st == S_GETUP) {
                if (dx < 1000) a.mx = -dir;
                else a.mx = dir;
                return a;
            }
            if (dx <= 1250) {
                if (Q.st == S_GUARD || Q.st == S_GSTUN) {
                    if (dx <= 1050 && iabs(dy) <= 300 &&
                        !ally_between_v(g, i, dir, 1050, 0, 1800, v)) {
                        a.act = A_THROW;
                        a.mx = dir;
                        return a;
                    }
                }
                if (Q.st == S_BREAK || Q.st == S_LAND || Q.st == S_JUMPSQ) {
                    if (!g.invul(Q) && !ally_between_v(g, i, dir, 1250, 200, 1600, v)) {
                        a.act = A_LIGHT;
                        return a;
                    }
                }
                if (!g.invul(Q) && !ally_between_v(g, i, dir, 1250, 200, 1600, v)) {
                    a.act = A_LIGHT;
                    return a;
                }
                if (dx < 800) {
                    a.mx = -dir;
                    return a;
                }
            }
        }

        // 远距离气功波
        if (P.en >= cf.en_bar && P.scd == 0 && P.skill == K_WAVE && P.plat >= -1 &&
            iabs(dy) < 800 && dx > 1350 && dx < 9000 && !g.invul(Q)) {
            if (!ally_between_v(g, i, dir, 9000, 700, 1300, v)) {
                a.act = A_SKILL;
                a.mx = 0;
                return a;
            }
        }

        // 冲刺接近
        if (dx > 2000 && dx < 5200 && iabs(dy) < 600 && P.dcd == 0 &&
            !ally_between_v(g, i, dir, 1400, 0, 1800, v)) {
            a.act = A_DASH;
            a.mx = dir;
            return a;
        }

        a.mx = dir;
        return a;
    }

    // 我方后续策略（与通用策略一致，保留接口以便单独调优）
    Action my_policy(const Game& g, int i, const Player* const* v) const {
        return base_policy(g, i, v);
    }

    // 敌人在隐藏 6 步中可能采取的行动脚本
    Action script_action(const Game& g, int i, int style) const {
        if (style == 0) return base_policy(g, i, nullptr);
        Action a;
        const Player& P = g.p[i];
        if (!g.alive(i)) return a;
        const int q = pick_target_v(g, i, nullptr);
        if (q < 0) return a;
        const Player& Q = g.p[q];
        const Config& cf = g.cf;
        const i64 dir = Q.x >= P.x ? 1 : -1;
        const i64 dx = iabs(Q.x - P.x);
        const i64 dy = Q.y - P.y;
        const bool gr = P.plat >= -1;
        const bool freest = (P.st == S_IDLE || P.st == S_GUARD);
        if (P.st == S_HIT || P.st == S_AIRHIT || P.st == S_PULLED) return a;
        if (g.can_cancel(P)) {
            if (style == 4 || style == 13 || style == 14) {
                if (style == 4) a.act = A_LIGHT;
                else if (P.hit == 1) a.act = A_LIGHT;
            }
            return a;
        }
        if (!freest) return a;
        a.face = dir;
        switch (style) {
            case 1: a.mx = dir; break;
            case 2: a.mx = -dir; break;
            case 3:
                if (gr) a.act = A_GUARD;
                else a.mx = dir;
                break;
            case 4: a.act = A_LIGHT; break;
            case 5: a.act = A_HEAVY; break;
            case 6:
                if (gr) { a.act = A_THROW; a.mx = dir; }
                else a.mx = dir;
                break;
            case 7:
                if (gr && P.dcd == 0 && dx > 900) { a.act = A_DASH; a.mx = dir; }
                else if (dx <= 1250) a.act = A_LIGHT;
                else a.mx = dir;
                break;
            case 8:
                if (gr) { a.my = 1; a.mx = dir; }
                else if (dx <= 1200) a.act = A_LIGHT;
                else a.mx = dir;
                break;
            case 9:
                if (gr) { a.my = 1; a.mx = dir; }
                else if (dx <= 1200) {
                    if (dy < -300) { a.my = -1; a.act = A_HEAVY; }
                    else a.act = A_HEAVY;
                } else a.mx = dir;
                break;
            case 10:
                if (gr && (dy > 150 || dx <= 1250)) { a.my = 1; a.act = A_HEAVY; }
                else a.mx = dir;
                break;
            case 11:
                if (P.en >= cf.en_bar && P.scd == 0 && (gr || g.skill_air_ok((int)P.skill, false)))
                    a.act = A_SKILL;
                else a.mx = dir;
                break;
            case 12:
                if (P.en >= 3 * cf.en_bar && (gr || g.skill_air_ok((int)P.skill, true)))
                    a.act = A_SUPER;
                else a.mx = dir;
                break;
            case 13:
                if (dx <= 1250 && iabs(dy) <= 600) a.act = A_LIGHT;
                else a.mx = dir;
                break;
            case 14:
                if (gr && dx <= 1050 && iabs(dy) <= 300) { a.act = A_THROW; a.mx = dir; }
                else a.mx = dir;
                break;
            default: break;
        }
        return a;
    }

    // 由队友相邻两步状态反推其动作（用于团队局的历史重建）
    Action infer_ally(const Player& A, const Player& B) const {
        Action a;
        if (B.st == S_KO) return a;
        a.face = isign(B.face);
        if (B.st != A.st) {
            switch (B.st) {
                case S_L1: case S_L2: case S_L3: case S_AIRL: a.act = A_LIGHT; break;
                case S_HEAVY: a.act = A_HEAVY; break;
                case S_UPPER: a.act = A_HEAVY; a.my = 1; break;
                case S_AIRH: a.act = A_HEAVY; break;
                case S_SLAM: a.act = A_HEAVY; a.my = -1; break;
                case S_THROW: a.act = A_THROW; a.mx = isign(B.aux); break;
                case S_DASH: a.act = A_DASH; a.mx = isign(B.aux); break;
                case S_SKILL: a.act = A_SKILL; break;
                case S_SUPER: a.act = A_SUPER; break;
                case S_BURST: a.act = A_BURST; break;
                case S_JUMPSQ: a.my = 1; a.mx = isign(B.aux); break;
                case S_GUARD: a.act = A_GUARD; break;
                default: break;
            }
        } else {
            if (B.st == S_GUARD || B.st == S_GSTUN) a.act = A_GUARD;
            else if (B.st == S_IDLE) a.mx = isign(B.aux);
        }
        return a;
    }

    i64 state_diff(const Player& A, const Player& B) const {
        i64 c = 0;
        c += iabs(A.hp - B.hp) * 4;
        c += iabs(A.en - B.en) / 8;
        c += iabs(A.gd - B.gd) / 8;
        if (A.st != B.st) c += 400;
        else c += iabs(A.f - B.f) * 4;
        c += iabs(A.x - B.x) / 16 + iabs(A.y - B.y) / 16;
        c += iabs(A.vx - B.vx) / 16 + iabs(A.vy - B.vy) / 16;
        c += iabs(A.combo - B.combo) * 120;
        c += iabs(A.inv - B.inv) * 4;
        c += iabs(A.tprot - B.tprot) * 4;
        if (A.plat != B.plat) c += 80;
        c += iabs(A.dcd - B.dcd) / 4 + iabs(A.scd - B.scd) / 4;
        return c;
    }

    bool same_obj(const Obj& a, const Obj& b) const {
        return a.kind == b.kind && a.owner == b.owner && a.x == b.x && a.y == b.y &&
               a.vx == b.vx && a.vy == b.vy && a.age == b.age && a.arg == b.arg;
    }

    bool same_pred(const Game& A, const Game& B, const Obs& o) const {
        for (int j = 0; j < A.n; ++j) {
            if (o.ally(j)) continue;
            if (A.p[j].st == S_KO && B.p[j].st == S_KO) continue;
            if (A.p[j].x != B.p[j].x || A.p[j].y != B.p[j].y ||
                A.p[j].st != B.p[j].st || A.p[j].f != B.p[j].f ||
                A.p[j].hp != B.p[j].hp || A.p[j].en != B.p[j].en ||
                A.p[j].gd != B.p[j].gd || A.p[j].plat != B.p[j].plat ||
                A.p[j].vx != B.p[j].vx || A.p[j].vy != B.p[j].vy ||
                A.p[j].sub != B.p[j].sub || A.p[j].hit != B.p[j].hit ||
                A.p[j].face != B.p[j].face || A.p[j].inv != B.p[j].inv)
                return false;
        }
        Obj ea[MAXOBJ], eb[MAXOBJ];
        int na = 0, nb = 0;
        for (int k = 0; k < A.no && na < MAXOBJ; ++k)
            if (!o.ally((int)A.o[k].owner)) ea[na++] = A.o[k];
        for (int k = 0; k < B.no && nb < MAXOBJ; ++k)
            if (!o.ally((int)B.o[k].owner)) eb[nb++] = B.o[k];
        if (na != nb) return false;
        for (int i = 0; i < na; ++i) {
            bool found = false;
            for (int j = 0; j < nb; ++j)
                if (same_obj(ea[i], eb[j])) { found = true; break; }
            if (!found) return false;
        }
        return true;
    }

    double score_game(const Game& g, int me) const {
        const Config& cf = g.cf;
        const int n = g.n;
        const int myt = team(cf, me);
        if (g.over) {
            if (cf.mode == 2) {
                if (g.winner_team == myt) return 100000.0;
                if (g.winner_team == -1) return 0.0;
                return -100000.0;
            } else {
                if (g.winner == me) return 100000.0;
                if (g.winner == -1) return 0.0;
                return -100000.0;
            }
        }
        double s = 0.0;
        const Player& P = g.p[me];

        if (cf.mode == 2) {
            i64 th = 0, eh = 0;
            for (int j = 0; j < n; ++j) {
                if (team(cf, j) == myt) {
                    if (g.p[j].hp > 0 && g.p[j].st != S_KO) th += g.p[j].hp;
                } else {
                    if (g.p[j].hp > 0 && g.p[j].st != S_KO) eh += g.p[j].hp;
                    else s += 1500.0;
                }
            }
            s += (double)(th - eh);
            if (!g.alive(me)) s -= 4000.0;
            for (int j = 0; j < n; ++j) {
                if (team(cf, j) == myt) s += (double)g.p[j].en * 0.08;
                else s -= (double)g.p[j].en * 0.05;
            }
        } else if (cf.mode == 1) {
            i64 ehp = 0;
            int ne = 0;
            for (int j = 0; j < n; ++j) {
                if (j == me) continue;
                if (team(cf, j) == myt) continue;
                if (g.p[j].hp > 0 && g.p[j].st != S_KO) {
                    ehp += g.p[j].hp;
                    ++ne;
                } else {
                    s += 2500.0;
                }
            }
            if (!g.alive(me)) s -= 12000.0;
            s += (double)P.hp - (double)ehp * 0.6;
            s += (double)P.en * 0.10;
            for (int j = 0; j < n; ++j) {
                if (j == me) continue;
                if (team(cf, j) == myt) continue;
                if (g.p[j].hp > 0 && g.p[j].st != S_KO) {
                    s -= (double)g.p[j].en * 0.05;
                    if (g.p[j].hp <= 250 && iabs(g.p[j].x - P.x) + iabs(g.p[j].y - P.y) < 3500)
                        s += 100.0;
                }
            }
            int near = 0;
            for (int j = 0; j < n; ++j) {
                if (j == me) continue;
                if (team(cf, j) == myt) continue;
                if (g.p[j].hp > 0 && g.p[j].st != S_KO &&
                    iabs(g.p[j].x - P.x) < 1300 && iabs(g.p[j].y - P.y) < 900) ++near;
            }
            if (near >= 2) s -= 120.0 * (near - 1);
            if (ne == 0) s += 5000.0;
        } else {
            int q = pick_target_v(g, me, nullptr);
            if (q >= 0) {
                const Player& Q = g.p[q];
                s += (double)(P.hp - Q.hp);
                s += (double)(P.en - Q.en) * 0.10;
                if (P.st == S_HIT || P.st == S_AIRHIT || P.st == S_PULLED ||
                    P.st == S_LOCKED || P.st == S_THROWN) s -= 150.0;
                if (Q.st == S_HIT || Q.st == S_AIRHIT || Q.st == S_PULLED ||
                    Q.st == S_LOCKED || Q.st == S_THROWN || Q.st == S_BREAK ||
                    Q.st == S_LAND) s += 35.0;
                if (Q.st == S_DOWN || Q.st == S_GETUP) s += 20.0;
                if (g.invul(Q) && !g.invul(P)) s -= 25.0;
                if (P.st == S_LAND || P.st == S_BREAK) s -= 70.0;
                if (P.st == S_SLAM) s -= 18.0;
                if (P.st == S_THROW) s -= 25.0;
                if ((P.st == S_HEAVY || P.st == S_L3 || P.st == S_UPPER) &&
                    !P.hit && P.f > cf.mv[attack_move(P.st)].s + cf.mv[attack_move(P.st)].a)
                    s -= 22.0;
                if ((P.st == S_SKILL || P.st == S_SUPER) && P.sub == 2) s -= 28.0;
                if (P.st == S_DOWN || P.st == S_GETUP) s -= 12.0;
                if (Q.st == S_LAND) s += 55.0;
                if (Q.st == S_BREAK) s += 110.0;
                if (Q.st == S_GSTUN) s += 12.0;
                if (Q.st == S_THROW) s += 40.0;
                if ((Q.st == S_SKILL || Q.st == S_SUPER) && Q.sub == 2) s += 28.0;
                if ((Q.st == S_HEAVY || Q.st == S_L3 || Q.st == S_UPPER) &&
                    !Q.hit && Q.f > cf.mv[attack_move(Q.st)].s + cf.mv[attack_move(Q.st)].a)
                    s += 18.0;
                const i64 W = g.M().w;
                const i64 mw = imin(P.x, W - P.x);
                const i64 qw = imin(Q.x, W - Q.x);
                s += (double)(qw - mw) * 0.008;
                s -= (double)iabs(P.y - Q.y) * 0.008;
            }
        }

        // 场上物件价值 / 威胁
        for (int k = 0; k < g.no; ++k) {
            const Obj& w = g.o[k];
            const bool own = (team(cf, (int)w.owner) == myt);
            if (w.kind == O_WAVE) {
                if (own) s += 20.0;
                else if (iabs(w.y - (P.y + 1000)) < 900 && iabs(w.x - P.x) < 1800) s -= 35.0;
            } else if (w.kind == O_MINE) {
                if (own) s += 8.0;
                else if (w.arg == 1 && iabs(w.x - P.x) < 1000 && iabs(w.y - P.y) < 700) s -= 60.0;
            } else if (w.kind == O_BEAM) {
                if (own) s += 40.0;
                else if (iabs(w.y - (P.y + 950)) < 1000) s -= 80.0;
            }
        }
        return s;
    }

    struct Scn {
        Game g;
        i64 cost = 0;
        double w = 1.0;
        int nsnap = 0;
        i64 snapt[10];
        Player snap[10][MAXP];
    };

    static const int STYLES = 16;

    Action decide(const Obs& o) {
        t_start = Clk::now();
        remember(o);
        const int me = o.seat;
        const Config& cf = G.cf;
        Action none;
        const Player& mnow = o.me();
        if (mnow.st == S_KO || mnow.hp <= 0 || o.nearest() < 0) {
            acth[o.t % 64] = none;
            hact[o.t % 64] = true;
            return none;
        }

        i64 D = cf.delay;
        if (D > 7) D = 7;
        if (D < 0) D = 0;
        const i64 tt = o.t > D ? o.t - D : 0;
        Game base = build_base(o, (int)tt);

        int primary = -1;
        {
            i64 bd = 0;
            for (int j = 0; j < o.n; ++j) {
                if (o.ally(j)) continue;
                if (!base.alive(j)) continue;
                const i64 d = iabs(base.p[j].x - base.p[me].x) + iabs(base.p[j].y - base.p[me].y);
                if (primary < 0 || d < bd) {
                    primary = j;
                    bd = d;
                }
            }
        }

        static Scn sc[STYLES];
        int nsc = 0;
        const int nstyles = (tt >= o.t) ? 1 : STYLES;
        static const int styleOrder[STYLES] = {0, 1, 11, 12, 13, 6, 5, 4, 3, 7, 8, 10, 14, 9, 2, 15};
        for (int si2 = 0; si2 < nstyles; ++si2) {
            const int style = (nstyles == 1) ? 0 : styleOrder[si2];
            Scn& S = sc[nsc];
            S.g = base;
            S.cost = 0;
            S.w = 1.0;
            S.nsnap = 0;
            S.snapt[0] = tt;
            for (int j = 0; j < o.n; ++j) S.snap[0][j] = S.g.p[j];
            S.nsnap = 1;
            for (i64 s = tt; s < o.t; ++s) {
                Action acts[MAXP];
                for (int j = 0; j < o.n; ++j) {
                    if (o.ally(j)) {
                        if (j == me) {
                            int si = (int)(s % 64);
                            acts[j] = hact[si] ? acth[si] : Action();
                        } else {
                            const Player& oldp = hist[s % 64].p[j];
                            const Player& newp = hist[(s + 1) % 64].p[j];
                            acts[j] = infer_ally(oldp, newp);
                        }
                    } else {
                        int stl = (j == primary) ? style : 0;
                        acts[j] = script_action(S.g, j, stl);
                    }
                }
                S.g.step(acts);
                for (int j = 0; j < o.n; ++j) {
                    if (o.ally(j)) {
                        const Player& actualJ = hist[(s + 1) % 64].p[j];
                        i64 d = state_diff(S.g.p[j], actualJ);
                        S.cost += (j == me) ? d : (d / 3);
                    }
                }
                for (int j = 0; j < o.n; ++j)
                    if (o.ally(j)) S.g.p[j] = hist[(s + 1) % 64].p[j];
                S.g.over = false;
                S.g.winner = -1;
                S.g.winner_team = -1;
                if (S.nsnap < 10) {
                    S.snapt[S.nsnap] = s + 1;
                    for (int j = 0; j < o.n; ++j) S.snap[S.nsnap][j] = S.g.p[j];
                    ++S.nsnap;
                }
            }
            rebuild_ally_objs(S.g, o);
            ++nsc;
        }

        // 按一致性排序并去重
        int ord[STYLES];
        for (int i = 0; i < nsc; ++i) ord[i] = i;
        for (int i = 0; i < nsc; ++i) {
            int b = i;
            for (int j = i + 1; j < nsc; ++j)
                if (sc[ord[j]].cost < sc[ord[b]].cost) b = j;
            if (b != i) {
                int tmp = ord[i];
                ord[i] = ord[b];
                ord[b] = tmp;
            }
        }
        const i64 mincost = sc[ord[0]].cost;
        const int maxuse = (o.n <= 2) ? 10 : 6;
        int use[STYLES];
        int nuse = 0;
        for (int k = 0; k < nsc && nuse < maxuse; ++k) {
            int idx = ord[k];
            bool dup = false;
            for (int u = 0; u < nuse; ++u)
                if (same_pred(sc[use[u]].g, sc[idx].g, o)) {
                    dup = true;
                    break;
                }
            if (dup) continue;
            sc[idx].w = 1.0 / (1.0 + (double)(sc[idx].cost - mincost) / 100.0);
            use[nuse++] = idx;
        }
        if (nuse == 0) {
            use[0] = ord[0];
            nuse = 1;
        }

        const Game& bestg = sc[use[0]].g;
        Action fallback = my_policy(bestg, me, nullptr);
        int tq = pick_target_v(bestg, me, nullptr);
        i64 dir = (tq >= 0) ? (bestg.p[tq].x >= mnow.x ? 1 : -1)
                            : (mnow.face != 0 ? mnow.face : 1);

        // 生成候选动作
        Action cands[32];
        int nc = 0;
        auto add_cand = [&](i64 mx, i64 my, i64 act, i64 face) {
            Action a;
            a.mx = mx;
            a.my = my;
            a.act = act;
            a.face = face;
            for (int i = 0; i < nc; ++i)
                if (cands[i].mx == a.mx && cands[i].my == a.my &&
                    cands[i].act == a.act && cands[i].face == a.face) return;
            if (nc < 32) cands[nc++] = a;
        };
        add_cand(fallback.mx, fallback.my, fallback.act, fallback.face);

        const bool freest = (mnow.st == S_IDLE || mnow.st == S_GUARD);
        const int am = attack_move(mnow.st);
        const bool canc = (am >= 0 && mnow.hit && mnow.f > cf.mv[am].s);
        const bool upperjump = (mnow.st == S_UPPER && mnow.hit == 1 &&
                                mnow.f > cf.mv[M_UPPER].s + cf.mv[M_UPPER].a);
        const bool hurt = (mnow.st == S_HIT || mnow.st == S_AIRHIT || mnow.st == S_PULLED);

        if (freest) {
            const bool gr = mnow.plat >= -1;
            add_cand(0, 0, 0, dir);
            add_cand(dir, 0, 0, dir);
            add_cand(-dir, 0, 0, dir);
            add_cand(0, 0, A_GUARD, dir);
            add_cand(0, 0, A_LIGHT, dir);
            add_cand(0, 0, A_HEAVY, dir);
            if (gr) {
                add_cand(0, 1, A_HEAVY, dir);
                add_cand(dir, 0, A_THROW, dir);
                add_cand(dir, 0, A_DASH, dir);
                add_cand(-dir, 0, A_DASH, dir);
                add_cand(dir, 1, 0, dir);
                add_cand(0, 1, 0, dir);
                if (mnow.plat >= 0) add_cand(0, -1, 0, dir);
                if (mnow.en >= cf.en_bar && mnow.scd == 0) add_cand(0, 0, A_SKILL, dir);
                if (mnow.en >= 3 * cf.en_bar) add_cand(0, 0, A_SUPER, dir);
            } else {
                add_cand(dir, 0, A_LIGHT, dir);
                add_cand(dir, 0, A_HEAVY, dir);
                add_cand(0, -1, A_HEAVY, dir);
                add_cand(dir, -1, A_HEAVY, dir);
                add_cand(0, 1, 0, dir);
                if (mnow.en >= cf.en_bar && mnow.scd == 0) add_cand(0, 0, A_SKILL, dir);
                if (mnow.en >= 3 * cf.en_bar) add_cand(0, 0, A_SUPER, dir);
            }
        }
        if (canc || upperjump) {
            add_cand(0, 0, 0, 0);
            add_cand(0, 0, A_LIGHT, 0);
            add_cand(0, 0, A_HEAVY, 0);
            if (mnow.plat >= -1) {
                add_cand(0, 1, A_HEAVY, 0);
                if (mnow.en >= cf.en_bar && mnow.scd == 0) add_cand(0, 0, A_SKILL, 0);
                if (mnow.en >= 3 * cf.en_bar) add_cand(0, 0, A_SUPER, 0);
            } else {
                add_cand(0, -1, A_HEAVY, 0);
                if (mnow.en >= cf.en_bar && mnow.scd == 0) add_cand(0, 0, A_SKILL, 0);
                if (mnow.en >= 3 * cf.en_bar) add_cand(0, 0, A_SUPER, 0);
            }
            if (upperjump) add_cand(0, 1, 0, dir);
        }
        if (hurt) {
            add_cand(0, 0, A_BURST, 0);
            add_cand(0, 0, 0, 0);
        }

        const int H = (o.n <= 2) ? 26 : 16;
        const i64 budget = (o.n <= 2) ? 4500 : 3000;
        static const int RING = 72;

        double best_score = -1e18;
        Action best = fallback;

        for (int ci = 0; ci < nc; ++ci) {
            if (ci > 0 && elapsed_us() > budget) break;
            bool abort = false;
            double tot = 0.0, wsum = 0.0;
            for (int si = 0; si < nuse; ++si) {
                if (ci > 0 && elapsed_us() > budget) {
                    abort = true;
                    break;
                }
                const Scn& S = sc[use[si]];
                Game g = S.g;
                Player rp[RING][MAXP];
                for (int k = 0; k < S.nsnap; ++k) {
                    int slot = (int)(S.snapt[k] % RING);
                    for (int j = 0; j < g.n; ++j) rp[slot][j] = S.snap[k][j];
                }
                for (int stp = 0; stp < H; ++stp) {
                    const i64 T = g.t;
                    i64 dt = T - g.cf.delay;
                    if (dt < 0) dt = 0;
                    const int dslot = (int)(dt % RING);
                    Action acts[MAXP];
                    for (int i = 0; i < g.n; ++i) {
                        if (stp == 0 && i == me) {
                            acts[i] = cands[ci];
                        } else {
                            const Player* vp[MAXP];
                            for (int j = 0; j < g.n; ++j)
                                vp[j] = (team(g.cf, j) == team(g.cf, i)) ? &g.p[j] : &rp[dslot][j];
                            if (team(g.cf, i) == team(g.cf, me))
                                acts[i] = my_policy(g, i, vp);
                            else
                                acts[i] = base_policy(g, i, vp);
                        }
                    }
                    g.step(acts);
                    int ns = (int)(g.t % RING);
                    for (int j = 0; j < g.n; ++j) rp[ns][j] = g.p[j];
                    if (g.over) break;
                }
                const double v = score_game(g, me);
                tot += S.w * v;
                wsum += S.w;
            }
            if (abort) break;
            if (wsum > 0.0) {
                double scv = tot / wsum;
                if (scv > best_score) {
                    best_score = scv;
                    best = cands[ci];
                }
            }
        }

        // 台词
        if (o.t == 0) {
            best.last_words = "纵死不悔，来世再战！";
            best.victory = "武林之巅，不过如此！";
            best.say = "请多指教！";
        } else if (best.act == A_SUPER) {
            best.say = "气贯长虹！";
        } else if (best.act == A_SKILL) {
            best.say = "破浪！";
        } else if (best.act == A_LIGHT || best.act == A_HEAVY || best.act == A_THROW) {
            best.say = "破！";
        }

        // 组队消息
        if (cf.mode == 2 && o.grouped) {
            int tgt = pick_target_v(bestg, me, nullptr);
            if (mnow.hp * 100 <= G.max_hp(me) * 35) {
                best.msg.intent = 2;
                best.msg.side = 0;
                best.msg.target = tgt;
            } else if (tgt >= 0) {
                best.msg.intent = 1;
                best.msg.side = 0;
                best.msg.target = tgt;
            }
        }

        int hi = (int)(o.t % 64);
        acth[hi] = best;
        hact[hi] = true;
        return best;
    }
};

FIGHT_MAIN(Bot)

