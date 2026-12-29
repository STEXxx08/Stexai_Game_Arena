// One isolated instance per deployment. Never use the test command-line override.
struct TurretRunner {
    struct Instance {
        int owner = -1;
        i64 age = 0, generation = -1;
        bool pending = false;
        std::unique_ptr<Player> process;
    };
    Instance towers[2];
    i64 ticks = 0, holds = 0, faults = 0;

    static std::string header(const hexarena::Game& g, int id) {
        const auto xy = g.site_xy(id);
        std::ostringstream s;
        s << "HEXARENA_TURRET 1\n" << id << ' ' << xy[0] << ' ' << -xy[1] << ' '
          << g.cfg.walls.size() << ' ' << g.cfg.payload.ledges.size() << '\n';
        for (const auto& w : g.cfg.walls)
            s << w.x0 << ' ' << -w.y1 << ' ' << w.x1 << ' ' << -w.y0 << '\n';
        for (const auto& e : g.cfg.payload.ledges)
            s << e[0] << ' ' << -e[1] << ' ' << e[2] << ' ' << -e[3] << ' ' << -e[4] << '\n';
        return s.str();
    }

    static std::string frame(const hexarena::Game& g, int id) {
        const auto& site = g.site[id];
        std::ostringstream s;
        s << g.t << ' ' << site.hp << ' ' << std::max<i64>(0, site.ready-g.t) << ' '
          << site.burst << ' ' << g.cart_x << ' ' << -g.cart_y << ' ' << g.cart_progress << '\n';
        // Same visibility as the defender, independent of the 65000 firing radius.
        // No private messages, SP, disabled seat, or hidden coordinates.
        for (int p=0; p<5; ++p) {
            const auto& u = g.units[p];
            if (!u.alive || g.hidden_for(g.units[site.owner], u)) {
                s << "0 0 0 0 0 0 0 0 0 0 0\n";
                continue;
            }
            s << "1 " << u.x << ' ' << -u.y << ' ' << u.hp << ' ' << u.shield << ' '
              << u.lo.body << ' ' << u.lo.main_w << ' ' << u.invuln_t << ' ' << u.deflect_t
              << ' ' << u.stun_t << ' ' << int(g.in_own_spawn(u)) << '\n';
        }
        return s.str();
    }

    void ask(const hexarena::Game& g, const std::vector<std::unique_ptr<Player>>& players,
             const std::shared_ptr<Notifier>& note) {
        for (int id=0; id<2; ++id) {
            auto& a = towers[id];
            const int owner = g.site[id].owner;
            if (a.owner != owner || a.generation != g.site[id].generation) {
                a = Instance{};
                a.owner = owner;
                a.generation = g.site[id].generation;
                if (owner < 3 || owner > 4 || !players[owner]->has_turret) continue;
                const auto& src = *players[owner];
                a.process = std::make_unique<Player>();
                auto& p = *a.process;
                p.is_turret = true;
                p.path = src.path;
                p.slot = 6 + id;
                p.game = src.game;
                p.start(header(g,id) + frame(g,id), note);
            } else if (a.process) {
                a.process->ask(frame(g,id), a.age);
            }
            a.pending = bool(a.process);
        }
    }

    bool poll(hexarena::Game& g, std::string* replay, i64 tick) {
        bool done = true;
        for (int id=0; id<2; ++id) {
            auto& a = towers[id];
            if (!a.pending) continue;
            hexarena::Action result;
            if (!a.process->poll(a.age,result)) { done = false; continue; }
            a.pending = false;
            ++a.age;
            ++ticks;
            if (!result.ok || a.process->dead) {
                ++faults;
                if (replay) {
                    const auto& log = a.process->faults;
                    *replay += "TURRET_FAULT " + std::to_string(tick) + " " + std::to_string(id) + " " +
                               (log.empty() ? "lost" : log.back().kind) + "\n";
                }
                a.process->kill_tree();
                a.process.reset(); // keep owner latched; retry only on redeployment
                continue;
            }
            if (result.arg0 == -1) ++holds;
            g.turret_order[id] = result.arg0 == -1 ? -1 : hexarena::mirror_mdeg(result.arg0);
        }
        return done;
    }
};
