"""Compare C++ submissions using normalized token windows and report review locations."""

import bisect
import hashlib
import itertools
import re
from collections import defaultdict
from dataclasses import dataclass
from pathlib import Path

CPP_SUFFIXES = {'.cpp', '.cc', '.cxx', '.h', '.hpp', '.hxx'}
GRAM_SIZE = 20
MIN_SHARED_GRAMS = 20
KEYWORDS = frozenset('''
alignas alignof and and_eq asm auto bitand bitor bool break case catch char char8_t
char16_t char32_t class compl concept const consteval constexpr constinit const_cast
continue co_await co_return co_yield decltype default delete do double dynamic_cast
else enum explicit export extern false float for friend goto if inline int long
mutable namespace new noexcept not not_eq nullptr operator or or_eq private protected
public register reinterpret_cast requires return short signed sizeof static
static_assert static_cast struct switch template this thread_local throw true try
typedef typeid typename union unsigned using virtual void volatile wchar_t while xor xor_eq
std main include define ifdef ifndef endif pragma
'''.split())

TOKEN = re.compile(r'''
    (?P<comment>//(?:\\\r?\n|[^\r\n])*|/\*[\s\S]*?(?:\*/|\Z))
  | (?:u8|[uUL])?R"(?P<delimiter>[^()\s\\]{0,16})\([\s\S]*?\)(?P=delimiter)"
  | (?:u8|[uUL])?(?:"(?:\\[\s\S]|[^"\\\n])*"|'(?:\\[\s\S]|[^'\\\n])*')
  | (?P<number>(?:\d|\.\d)(?:[eEpP][+-]|[\w.]|'(?=\w))*)
  | (?P<identifier>[^\W\d]\w*)
  | ::|->\*|->|\.\*|\.\.\.|<<=|>>=|<=>|<<|>>|[+\-*/%&|^!=<>]=|\+\+|--|&&|\|\|
  | \S
''', re.VERBOSE)


@dataclass
class Source:
    player: str
    filename: str
    lines: list[int]
    grams: dict[bytes, list[int]]


def fingerprint(path: Path, player='', filename=''):
    text = path.read_text(encoding='utf-8-sig', errors='replace')
    newlines = [match.start() for match in re.finditer('\n', text)]
    tokens = [(m.group(), m.group('identifier') is not None and m.group() not in KEYWORDS,
               bisect.bisect_left(newlines, m.start()) + 1)
              for m in TOKEN.finditer(text) if m.group('comment') is None]
    grams = defaultdict(list)
    for start in range(len(tokens) - GRAM_SIZE + 1):
        identifiers = {}
        normalized = []
        for value, rename, _ in tokens[start:start + GRAM_SIZE]:
            if rename:
                # Preserve which occurrences refer to the same spelling, even across a rename.
                value = '$' + str(identifiers.setdefault(value, len(identifiers)))
            normalized.append(value)
        key = hashlib.blake2b('\0'.join(normalized).encode('utf-8'), digest_size=12).digest()
        grams[key].append(start)
    return Source(player, filename, [line for _, _, line in tokens], dict(grams))


def source_files(directory: Path):
    root = directory.resolve()
    for path in sorted(directory.rglob('*')):
        if (path.suffix.lower() in CPP_SUFFIXES and path.is_file() and
                not path.is_symlink() and path.resolve().is_relative_to(root)):
            yield path


def load_submissions(player_dirs, common_paths):
    common = set()
    for path in common_paths:
        for source in source_files(path) if path.is_dir() else (path,):
            common.update(fingerprint(source).grams)
    submissions = []
    for player, directory in player_dirs.items():
        submission = directory / 'submission'
        if not submission.resolve().is_relative_to(directory.resolve()):
            continue
        for path in source_files(submission):
            source = fingerprint(path, player, path.relative_to(directory).as_posix())
            source.grams = {key: locs for key, locs in source.grams.items() if key not in common}
            submissions.append(source)
    return submissions


def matching_spans(left, right, shared):
    # Consecutive shared grams at the same offset identify a contiguous source fragment.
    runs = defaultdict(list)
    for key in shared:
        for a in left.grams[key][:8]:
            for b in right.grams[key][:8]:
                runs[b - a].append(a)
    spans = []
    for offset, positions in runs.items():
        start = end = None
        for position in sorted(positions):
            if end is not None and position != end + 1:
                spans.append((end - start + GRAM_SIZE, start, start + offset))
                start = None
            if start is None:
                start = position
            end = position
        if end is not None:
            spans.append((end - start + GRAM_SIZE, start, start + offset))

    reported = []
    for length, a, b in sorted(spans, key=lambda item: (-item[0], item[1], item[2])):
        first = (left.lines[a], left.lines[a + length - 1])
        second = (right.lines[b], right.lines[b + length - 1])
        if any(first[0] <= x[1] and x[0] <= first[1] and second[0] <= y[1] and y[0] <= second[1]
               for x, y, _ in reported):
            continue
        reported.append((first, second, length))
        if len(reported) == 5:
            break
    return reported


def find_matches(submissions, threshold):
    matches = []
    for left, right in itertools.combinations(submissions, 2):
        if left.player == right.player:
            continue
        shared = left.grams.keys() & right.grams.keys()
        if len(shared) < MIN_SHARED_GRAMS:
            continue
        jaccard = len(shared) / (len(left.grams) + len(right.grams) - len(shared))
        containment = len(shared) / min(len(left.grams), len(right.grams))
        similarity = max(jaccard, containment)
        if similarity > threshold:
            matches.append((similarity, jaccard, left, right, matching_spans(left, right, shared)))
    return sorted(matches, key=lambda match: (-match[0], -match[1], match[2].player, match[3].player,
                                               match[2].filename, match[3].filename))
