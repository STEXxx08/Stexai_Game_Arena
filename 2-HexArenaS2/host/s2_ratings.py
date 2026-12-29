"""HexArena S2 order-invariant rating & scoring engine.

Provides:
- Bradley-Terry (2-player Payload) and Plackett-Luce / Multinomial Logit
  (3-team Crown) Maximum Likelihood Estimation via Hunter's MM algorithm.
  Ratings are completely invariant to match order and mapped to an Elo-like
  scale: 400 * log10(gamma_i / gamma_anchor), with the official baseline
  anchored at 0.00.
- Point-based standings (+3 win, +1 draw, 0 loss) for Payload and Crown.
- Halftime solo combined ranking (0.3 * crown + 0.4 * payload) and
  top-bottom 2-player team pairing (1+12, 2+11, ..., 6+7).
- Finals combined ranking:
    0.3 * solo_crown_pts + 0.4 * solo_payload_pts + 0.3 * (team_crown_pts / 2)
"""
import math


def fit_choice_ratings(n_players: int, events: list, anchor_idx=None, *,
                       prior: float = 0.05, max_iter: int = 500, tol: float = 1e-10) -> list:
    """Fit order-invariant strength ratings via MM iterations.

    Args:
        n_players: Total number of participants in the rating pool.
        events: List of tuples (participants, winners), where:
            - participants: tuple/list of distinct player indices in the match
              (length 2 for Payload, length 3 for Crown).
            - winners: tuple/list of winning player indices (length 1 for sole
              winner, length 2 or 3 for tied 1st place; fractional win credit
              1 / len(winners) is awarded to each tied winner).
        anchor_idx: Optional index whose rating is shifted to 0.00. If None,
            ratings are zero-centered by mean.
        prior: Weak Bayesian regularization (virtual prior weight against a
            reference strength of 1.0) guaranteeing finite, unique convergence
            even for 100% or 0% win rates.

    Returns:
        List of float ratings (length n_players) on the 400*log10 scale.
    """
    if n_players <= 0:
        return []
    if not events:
        return [0.0] * n_players

    wins = [prior] * n_players
    participations = [[] for _ in range(n_players)]
    event_parts = []
    for idx, (parts, winners) in enumerate(events):
        parts_t = tuple(parts)
        event_parts.append(parts_t)
        if winners:
            share = 1.0 / len(winners)
            for w in winners:
                wins[w] += share
        for p in parts_t:
            participations[p].append(idx)

    gamma = [1.0] * n_players
    for _ in range(max_iter):
        event_sums = [sum(gamma[p] for p in parts) for parts in event_parts]
        new_gamma = [0.0] * n_players
        for i in range(n_players):
            denom = prior  # reference gamma = 1.0
            for e_idx in participations[i]:
                denom += 1.0 / event_sums[e_idx]
            new_gamma[i] = wins[i] / denom if denom > 0.0 else 1.0

        # Normalize geometric mean to 1.0 to prevent underflow/overflow
        log_mean = sum(math.log(max(g, 1e-300)) for g in new_gamma) / n_players
        scale = math.exp(log_mean)
        new_gamma = [g / scale for g in new_gamma]

        max_diff = max(abs(math.log(max(a, 1e-300)) - math.log(max(b, 1e-300)))
                       for a, b in zip(new_gamma, gamma))
        gamma = new_gamma
        if max_diff < tol:
            break

    raw = [400.0 * math.log10(max(g, 1e-300)) for g in gamma]
    if anchor_idx is not None and 0 <= anchor_idx < n_players:
        shift = raw[anchor_idx]
    else:
        shift = sum(raw) / n_players
    return [round(r - shift, 2) for r in raw]


def payload_outcome(game: dict) -> tuple:
    """Return (winner_slot, best_a, best_b, fin_a, fin_b, def_a, def_b) for a 2-half Payload game."""
    pinfo = game.get('payload') or {}
    best = pinfo.get('best', [0, 0])
    fin = pinfo.get('finish_tick', [0, 0])
    def_score = pinfo.get('def_score', game.get('score', [0, 0]))
    winner = int(pinfo.get('winner', -1))
    return winner, int(best[0]), int(best[1]), int(fin[0]), int(fin[1]), int(def_score[0]), int(def_score[1])


def crown_outcome(game: dict) -> tuple:
    """Return (winner_slot, ranks_list, scores_list, holds_list) for a 3-team Crown game."""
    cinfo = game.get('crown') or {}
    scores = [int(x) for x in game.get('score', [0, 0, 0])[:3]]
    holds = [int(x) for x in cinfo.get('hold', [0, 0, 0])[:3]]
    ranks = [int(x) for x in cinfo.get('ranks', [1, 1, 1])[:3]]
    winner = int(cinfo.get('winner', -1))
    return winner, ranks, scores, holds


def pair_halftime_teams(halftime_rows: list) -> list:
    """Pair ranked 1..N players top-to-bottom: (1, N), (2, N-1), ...

    Returns list of dicts with team_id, name, members (2 pids, higher rank at seat 0),
    ranks, seat_rule='halftime_paired', source='halftime_paired'.
    """
    n = len(halftime_rows)
    if n < 2 or n % 2 != 0:
        raise ValueError(f'自动两人配对要求参赛人数为正偶数，当前为 {n}')
    ordered = sorted(halftime_rows, key=lambda r: r['rank'])
    teams = []
    for idx in range(n // 2):
        hi = ordered[idx]
        lo = ordered[n - 1 - idx]
        name = f'Team{idx + 1}'
        members = [str(hi['player_id']), str(lo['player_id'])]
        teams.append({
            'team_id': name,
            'name': name,
            'team_name': name,
            'members': members,
            'member_ranks': [hi['rank'], lo['rank']],
            'seat_rule': 'halftime_paired',
            'seat_by_player': {members[0]: 0, members[1]: 1},
            'source': 'halftime_paired',
        })
    return teams


def compute_halftime_combined(crown_table: list, payload_table: list, roster=None) -> list:
    """Combine solo Crown (30%) and solo Payload (40%) for halftime ranking."""
    crown_by_pid = {str(r.get('player_ids', r['members'])[0]): r for r in crown_table}
    payload_by_pid = {str(r.get('player_ids', r['members'])[0]): r for r in payload_table}
    all_pids = sorted(set(crown_by_pid) | set(payload_by_pid),
                      key=lambda s: (0, int(s), s) if s.isdecimal() else (1, s))
    rows = []
    for pid in all_pids:
        cr = crown_by_pid.get(pid)
        pl = payload_by_pid.get(pid)
        if not cr or not pl:
            raise ValueError(f'选手 p{pid} 缺少中场皇冠或攻防成绩')
        score = round(0.3 * cr['pts'] + 0.4 * pl['pts'], 2)
        bt_weighted = round((0.3 * cr['rating'] + 0.4 * pl['rating']) / 0.7, 2)
        label = (roster or {}).get(pid, {}).get('model', f'p{pid}')
        rows.append({
            'player_id': pid,
            'player': label,
            'solo_crown_pts': cr['pts'],
            'solo_crown_rank': cr['rank'],
            'solo_crown_rating': cr['rating'],
            'solo_payload_pts': pl['pts'],
            'solo_payload_rank': pl['rank'],
            'solo_payload_rating': pl['rating'],
            'halftime_score': score,
            'bt_rating': bt_weighted,
            'faults': cr['faults'] + pl['faults'],
        })
    rows.sort(key=lambda r: (
        -r['halftime_score'],
        -(r['solo_crown_pts'] + r['solo_payload_pts']),
        -r['bt_rating'],
        r['faults'],
        (0, int(r['player_id']), r['player_id']) if r['player_id'].isdecimal() else (1, r['player_id']),
    ))
    for rank, row in enumerate(rows, 1):
        row['rank'] = rank
    return rows


def compute_finals_combined(solo_crown_table: list, solo_payload_table: list,
                            team_crown_table: list, roster=None) -> list:
    """Compute final S2 combined standings:
    0.3 * solo_crown_pts + 0.4 * solo_payload_pts + 0.3 * (team_crown_pts / 2).
    """
    crown_by_pid = {str(r.get('player_ids', r['members'])[0]): r for r in solo_crown_table}
    payload_by_pid = {str(r.get('player_ids', r['members'])[0]): r for r in solo_payload_table}
    team_by_pid = {}
    for trow in team_crown_table:
        for pid in trow.get('player_ids', trow['members']):
            team_by_pid[str(pid)] = trow

    all_pids = sorted(set(crown_by_pid) | set(payload_by_pid),
                      key=lambda s: (0, int(s), s) if s.isdecimal() else (1, s))
    rows = []
    for pid in all_pids:
        cr = crown_by_pid.get(pid)
        pl = payload_by_pid.get(pid)
        tm = team_by_pid.get(pid)
        if not cr or not pl or not tm:
            raise ValueError(f'选手 p{pid} 缺少终场单项成绩（皇冠/攻防/团队）')
        team_share = tm['pts'] / 2.0
        final_score = round(0.3 * cr['pts'] + 0.4 * pl['pts'] + 0.3 * team_share, 3)
        bt_combined = round(0.3 * cr['rating'] + 0.4 * pl['rating'] + 0.3 * tm['rating'], 2)
        label = (roster or {}).get(pid, {}).get('model', f'p{pid}')
        rows.append({
            'player_id': pid,
            'player': label,
            'solo_crown_pts': cr['pts'],
            'solo_crown_rank': cr['rank'],
            'solo_crown_rating': cr['rating'],
            'solo_payload_pts': pl['pts'],
            'solo_payload_rank': pl['rank'],
            'solo_payload_rating': pl['rating'],
            'team_name': tm['name'],
            'team_crown_pts': tm['pts'],
            'team_crown_share': round(team_share, 2),
            'team_crown_rank': tm['rank'],
            'team_crown_rating': tm['rating'],
            'final_score': final_score,
            'bt_rating': bt_combined,
            'faults': cr['faults'] + pl['faults'] + tm['faults'],
        })
    rows.sort(key=lambda r: (
        -r['final_score'],
        -(r['solo_crown_pts'] + r['solo_payload_pts']),
        -r['team_crown_pts'],
        -r['bt_rating'],
        r['faults'],
        (0, int(r['player_id']), r['player_id']) if r['player_id'].isdecimal() else (1, r['player_id']),
    ))
    for rank, row in enumerate(rows, 1):
        row['rank'] = rank
    return rows
