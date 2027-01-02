#!/usr/bin/env python3
"""Roadmap coverage must survive coordinated deletion and label drift."""
import copy
import json
from pathlib import Path
import shutil
import tempfile
import unittest

from feature_status_roadmap import SPECS, atom_id, validate_roadmap_inventory
from validate_feature_status import split_row, validate

ROOT = Path(__file__).resolve().parents[3]


class TestRoadmapInventory(unittest.TestCase):
    def setUp(self):
        self.ledger = (ROOT / 'docs/design/FEATURE-STATUS.md').read_text(encoding='utf-8')
        self.rows = [(n, split_row(line)) for n, line in enumerate(self.ledger.splitlines(), 1)
                     if line.startswith('| G2-')]
        self.row_map = {cells[0]: cells for _, cells in self.rows}
        self.index = {a['id']: a for a in json.loads((ROOT / 'docs/design/feature-status-source-index.json').read_text(encoding='utf-8'))['atoms']}
        self.manifest = json.loads((ROOT / 'docs/design/feature-status-atoms.json').read_text(encoding='utf-8'))

    def test_all_independent_source_clauses_have_bounded_proposal_owners(self):
        self.assertEqual(validate_roadmap_inventory(ROOT, self.rows), [])
        source_lines = (ROOT / 'docs/design/roadmap/ROADMAP-v1-plus.md').read_text(encoding='utf-8').splitlines()
        for spec in SPECS:
            ident = atom_id(spec)
            with self.subTest(atom=ident):
                excerpt = '\n'.join(source_lines[50:53]) if ident == 'G2-ROADMAP-3-BYTE-IDENTICAL' else source_lines[spec[2] - 1]
                self.assertEqual(self.index[ident]['source_excerpt'], excerpt)
                self.assertEqual(self.row_map[ident][3], '[diusulkan]')
                self.assertEqual(self.manifest[ident]['fixtures'], [])
                self.assertEqual(self.manifest[ident]['assertions'], [])
                self.assertIn(self.index[ident]['source_anchor'].split('#')[1], self.row_map[ident][6])
                self.assertIn(spec[4], self.row_map[ident][4])

    def test_deletion_from_all_three_surfaces_is_still_rejected(self):
        with tempfile.TemporaryDirectory(prefix='g2-roadmap-inventory-') as directory:
            root = Path(directory)
            shutil.copytree(ROOT / 'docs/design', root / 'docs/design')
            ident = atom_id(SPECS[0])
            p = root / 'docs/design/FEATURE-STATUS.md'
            p.write_text('\n'.join(line for line in self.ledger.splitlines() if not line.startswith('| ' + ident + ' |')) + '\n', encoding='utf-8')
            p = root / 'docs/design/feature-status-atoms.json'
            manifest = copy.deepcopy(self.manifest)
            del manifest[ident]
            p.write_text(json.dumps(manifest), encoding='utf-8')
            p = root / 'docs/design/feature-status-source-index.json'
            index = json.loads(p.read_text(encoding='utf-8'))
            index['atoms'] = [a for a in index['atoms'] if a['id'] != ident]
            p.write_text(json.dumps(index), encoding='utf-8')
            self.assertTrue(any('missing canonical owner ' + ident in error for error in validate(root)))

    def test_label_scope_and_source_drift_are_rejected(self):
        for field, replacement in ((3, '[diputuskan]'), (4, 'A different contract'), (1, 'ROADMAP:9')):
            with self.subTest(field=field):
                rows = copy.deepcopy(self.rows)
                ident = atom_id(SPECS[0])
                next(c for _, c in rows if c[0] == ident)[field] = replacement
                self.assertTrue(validate_roadmap_inventory(ROOT, rows))

    def test_counts_reconcile_and_ratified_owners_are_not_promoted(self):
        counts = {label: sum(c[3] == label for c in self.row_map.values())
                  for label in ('[diterima compiler]', '[diputuskan]', '[diusulkan]')}
        # 55 + 4 promoted 2026-12-18 (Char.from, float saturating cast,
        # NaN-to-zero, fptosi.sat lowering; fixture-gated in the ledger)
        # + 1 nested pick pattern payload (G2-PRD-4-PATTERN-PAYLOAD)
        # + 1 Vec growth (G2-PRD-2-VEC-GROWTH, ratified 2026-12-19).
        # Keputusan-final integration 2026-12-19/20 reconciles the
        # ledger at 509 ID: 95 accepted, 290 decided, 124 proposed
        # after integration batch 12 (builtin-case + Str/String pair)
        # (Str/String conversion pair
        # G2-PRD-12-STR-STRING-CONVERSION 2026-12-23)
        # (generic shape literal native
        # G2-GENERIC-SHAPE-LITERAL-NATIVE 2026-12-23)
        # (hand-written Default dispatch native
        # G2-DEFAULT-DISPATCH-NATIVE 2026-12-23)
        # (monomorphization closure native
        # G2-MONOMORPH-CLOSURE-NATIVE 2026-12-23)
        # (container/hand-written/ArenaError Show native
        # G2-CONTAINER-SHOW-NATIVE 2026-12-23)
        # (@derive(Show) construction-form native
        # G2-DERIVE-SHOW-NATIVE 2026-12-23)
        # (monomorphization method/owned native
        # G2-MONOMORPH-METHOD-OWNED-NATIVE 2026-12-23)
        # (monomorphization scalar native
        # G2-MONOMORPH-SCALAR-NATIVE 2026-12-22)
        # (@derive(Default) shape/container native
        # G2-DERIVE-DEFAULT-NATIVE 2026-12-22)
        # (cross-module method export G2-PRD-1-NEW 2026-12-21)
        # (to[T] promotion G2-PRD-20-NARROW-MAYBE 2026-12-21)
        # (Pool native G2-POOL-NATIVE, static take G2-STATIC-TAKE,
        # f-string native G2-FSTRING-NATIVE, and closure scalar
        # native G2-CLOSURE-NATIVE accepted 2026-12-21)
        # (overflow point 13 parent atom accepted via PR #54;
        # other parent section 22 atoms stay decided where a child
        # slice carries acceptance).
        # (builtin type names case-insensitive + fmt lowercase
        # G2-PRD-4-CONSTRUCTOR-CASE accepted 2026-12-23, and the
        # Str/String conversion pair G2-PRD-12-STR-STRING-CONVERSION
        # added accepted the same day: 509 ID, 95/290/124)
        # (String.from staged non-Str G2-PRD-12-STRING-FROM
        # promoted decided -> accepted 2026-12-23 on the
        # revise_bad_string_from_* rejection fixtures:
        # 509 ID, 96/289/124; Anchor Show native
        # G2-ANCHOR-SHOW-NATIVE added accepted 2026-12-23:
        # 510 ID, 97/289/124; the dead-name surface cleanup
        # then removes the one ledger row that existed only
        # to pin a removed method name,
        # G2-PRD-14-LEGACY-SLICE [diterima compiler]:
        # 509 ID, 96/289/124; Set/Map/Queue native gate 24 Des 2026
        # promotes SET/MAP/QUEUE/HASH-EQUALITY/EQUALITY (509 ID,
        # 101/284/124); std.string G2-STDLIB-STRING added
        # accepted 2026-12-30 integrasi65 (510 ID, 102/284/124);
        # std.process/std.io G2-STDLIB-PROCESS-IO added accepted
        # 2026-12-31 i68 (512 ID, 104/284/124); std.io buffered
        # G2-STDLIB-IO-BUFFERED added accepted 2026-12-31 i70
        # (513 ID, 105/284/124); package path dependency
        # G2-PACKAGE-PATH added accepted 2026-12-31 i71
        # (514 ID, 106/284/124); std.path/fs scalar/process
        # G2-STDLIB-PATH-FS added accepted 2026-12-31 i72
        # (515 ID, 107/284/124); Paw foundation G2-PAW-LOCK added
        # accepted 2026-12-31 i72 (516 ID, 108/284/124); Paw fetch
        # G2-PAW-FETCH added accepted 2026-12-31 i73
        # (517 ID, 109/284/124); std.fs read_dir/metadata
        # G2-STDLIB-READDIR-METADATA added accepted
        # 2026-12-31 i74 (518 ID, 110/284/124); stdlib
        # package G2-STDLIB-PACKAGE and compatibility
        # edition G2-COMPAT-EDITION added accepted
        # 2027-01-01 i75; union i74+i75 recount;
        # G2-TEXT-CHARS-COUNT added accepted 2027-01-01
        # (521 ID, 113/284/124); collection capacity
        # G2-PRD-2-COLLECTION-CAPACITY added accepted
        # 2027-01-02 D5 (522 ID, 114/284/124)
        self.assertEqual(counts['[diterima compiler]'], 114)
        self.assertEqual(counts['[diputuskan]'], 284)
        self.assertEqual(counts['[diusulkan]'], 16 + len(SPECS))
        self.assertIn(f'**{len(self.row_map)} ID**', self.ledger)
        for label, count in counts.items():
            self.assertIn(f'**{count} {label}**', self.ledger)
        for ident in ('G2-PRD-15-REWRITE', 'G2-PLAN-EDITION-STABILITY', 'G2-PRD-20-SEND',
                      'G2-PRD-20-SYNC', 'G2-PRD-20-CLOSURE-MOVE', 'G2-PLAN-ARENA-EXPERIMENTAL'):
            self.assertEqual(self.row_map[ident][3], '[diputuskan]')
        self.assertIn('G2 remains NOT CLOSED', self.ledger)

    def test_source_header_remains_proposal_not_ratification(self):
        source = (ROOT / 'docs/design/roadmap/ROADMAP-v1-plus.md').read_text(encoding='utf-8')
        self.assertIn('Everything in this document has **design-proposal** status.', source)
        # Self-hosting placement was superseded 2026-12-23 (starts at 0.5,
        # fully self-hosted toward 1.0; PRD decision); the roadmap body
        # below the banner remains unratified proposal archive.
        self.assertIn('Superseded 2026-12-23', source)
        self.assertIn('self-hosting starts at 0.5', source)
        self.assertNotIn('self-hosting starts after v1 is fulfilled', source)
        self.assertNotIn('### Atom proposal', source)
        self.assertEqual(len([c for c in self.row_map.values() if c[0].startswith('G2-ROADMAP-4-REWRITE-')]), 16)


if __name__ == '__main__':
    unittest.main()
