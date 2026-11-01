import ast
import os
from pathlib import Path
import shutil
import sqlite3
import struct
import subprocess
import tempfile
from types import SimpleNamespace
import unittest


ROOT = Path(__file__).resolve().parents[2]
SOURCE = Path(os.environ.get('COA_PLAYERBOTS_SOURCE', ROOT / 'module/src'))
FIELDS = ('guid', 'account', 'name', 'race', 'gender', 'skin', 'face', 'hairStyle', 'hairColor',
          'facialStyle', 'class', 'level', 'money')
FIXTURE = [
    (3, 1, 0, 1, 0, 0), (3, 1, 0, 1, 0, 2),
    (3, 1, 1, 1, 0, 0), (3, 1, 1, 1, 1, 2),
    (3, 1, 3, 1, 0, 0), (3, 1, 3, 1, 2, 4),
    (3, 1, 2, 1, 0, 0), (3, 1, 2, 1, 1, 4),
    (3, 1, 0, 0, 0, 15), (3, 1, 1, 0, 30, 15),
    (4, 1, 0, 1, 0, 15), (4, 1, 1, 1, 30, 15),
    (4, 1, 3, 1, 13, 17), (4, 1, 2, 1, 0, 17),
]


def definition(text, signature):
    start = text.index(signature)
    opening = text.index('{', start)
    if signature.startswith('ObjectGuid::LowType CloneCharacter('):
        opening = text.index('\n{', start) + 1
    depth, end = 1, opening + 1
    while depth:
        depth += (text[end] == '{') - (text[end] == '}')
        end += 1
    return text[start:end]


PREFIX = r'''
#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>
using uint8 = std::uint8_t;
using uint32 = std::uint32_t;
enum class HighGuid { Player };
struct ObjectGuid { using LowType = uint32; };
struct Generator { uint32 Generate() { return 100; } } generator;
struct ObjectManager
{
    template<HighGuid> Generator& GetGenerator() { return generator; }
} manager;
auto sObjectMgr = &manager;
struct Database
{
    void DirectExecute(std::string const& sql) { std::cout << sql << ";\n"; }
    template<class... T> void DirectExecute(char const*, T...) { }
} CharacterDatabase;
std::vector<std::string> const& CharacterColumns()
{
    static std::vector<std::string> columns{
        "guid", "account", "name", "race", "gender", "skin", "face", "hairStyle", "hairColor",
        "facialStyle", "class", "level", "money"};
    return columns;
}
struct CharSectionsEntry
{
    uint32 Race, Gender, GenType, Flags, Type, Color;
};
std::vector<CharSectionsEntry const*> sCharSectionsStore;
bool pickLast = false;
uint32 urand(uint32 low, uint32 high) { return pickLast ? high : low; }
#define LOG_ERROR(...) do {} while (false)
'''

SUFFIX = r'''
int main(int argc, char** argv)
{
    if (argc != 4) return 2;
    uint32 count;
    std::cin >> count;
    std::vector<CharSectionsEntry> rows(count);
    for (auto& row : rows)
    {
        std::cin >> row.Race >> row.Gender >> row.GenType >> row.Flags >> row.Type >> row.Color;
        sCharSectionsStore.push_back(&row);
    }
    pickLast = std::stoi(argv[3]) != 0;
    auto guid = CloneCharacter(1, 7, "Clone", uint8(std::stoi(argv[1])), uint8(std::stoi(argv[2])),
        {{"level", "60"}, {"skin", "15"}, {"face", "30"}});
    std::cerr << "GUID " << guid << '\n';
    return 0;
}
'''


class Appearance(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory(prefix='coa-bot-appearance-')
        cls.addClassCleanup(cls.temporary.cleanup)
        directory = Path(cls.temporary.name)
        cls.binary = directory / 'clone'
        text = (SOURCE / 'BotSpawnRandom.cpp').read_text(encoding='utf-8')
        helper = definition(text, 'std::optional<BotAppearance::Appearance> SelectBotAppearance(') \
            if 'std::optional<BotAppearance::Appearance> SelectBotAppearance(' in text else ''
        header = '#include "BotAppearance.h"\n' if (SOURCE / 'BotAppearance.h').exists() else ''
        source = directory / 'clone.cpp'
        source.write_text(PREFIX + header + helper + '\n' +
                          definition(text, 'ObjectGuid::LowType CloneCharacter(') + SUFFIX, encoding='utf-8')
        compiler = os.environ.get('CXX') or shutil.which('clang++') or shutil.which('g++')
        if not compiler:
            raise RuntimeError('A C++ compiler is required')
        subprocess.run([compiler, '-std=c++20', '-Wall', '-Wextra', '-I', str(SOURCE), str(source),
                        '-o', str(cls.binary)], check=True)

    def clone(self, rows, race=3, gender=1, last=False):
        payload = str(len(rows)) + '\n' + '\n'.join(' '.join(map(str, row)) for row in rows)
        result = subprocess.run([str(self.binary), str(race), str(gender), str(int(last))],
                                input=payload, text=True, capture_output=True, check=True)
        with sqlite3.connect(':memory:') as database:
            database.execute('CREATE TABLE characters (' + ','.join(
                f'{name} {"TEXT" if name == "name" else "INTEGER"}' for name in FIELDS) + ')')
            original = (1, 2, 'Template', 4, 1, 15, 30, 13, 17, 0, 27, 80, 12345)
            database.execute('INSERT INTO characters VALUES (' + ','.join('?' for _ in FIELDS) + ')', original)
            database.executescript(result.stdout)
            self.assertEqual(database.execute('SELECT * FROM characters WHERE guid=1').fetchone(), original)
            row = database.execute('SELECT * FROM characters WHERE guid=100').fetchone()
        return dict(zip(FIELDS, row)) if row else None

    def assert_compatible(self, character, rows):
        self.assertIsNotNone(character)
        race, gender = character['race'], character['gender']
        sections = {(r[2], r[4], r[5]) for r in rows if r[:2] == (race, gender) and r[3] & 1}
        self.assertIn((0, 0, character['skin']), sections)
        self.assertIn((1, character['face'], character['skin']), sections)
        self.assertIn((3, character['hairStyle'], character['hairColor']), sections)
        if any(r[2] == 2 and r[:2] == (race, gender) and r[3] & 1 for r in rows):
            self.assertIn((2, character['facialStyle'], character['hairColor']), sections)
        if any(r[2] == 4 and r[:2] == (race, gender) and r[3] & 1 for r in rows):
            self.assertIn((4, 0, character['skin']), sections)

    def test_clone_uses_compatible_appearance(self):
        character = self.clone(FIXTURE)
        self.assert_compatible(character, FIXTURE)
        self.assertEqual((character['class'], character['level'], character['money']), (27, 60, 12345))

    def test_sparse_customization_ids(self):
        character = self.clone(FIXTURE, last=True)
        self.assert_compatible(character, FIXTURE)
        self.assertEqual((character['skin'], character['face'], character['hairStyle'],
                          character['hairColor'], character['facialStyle']), (2, 1, 2, 4, 1))

    def test_unknown_race_and_missing_face_abort_before_insert(self):
        self.assertIsNone(self.clone(FIXTURE, race=99))
        self.assertIsNone(self.clone([r for r in FIXTURE if r[2] != 1]))

    def test_hair_color_requires_matching_facial_hair(self):
        rows = [r for r in FIXTURE if not (r[:2] == (3, 1) and r[2] == 2 and r[5] == 4)]
        self.assert_compatible(self.clone(rows, last=True), rows)

    def test_offline_factory_preserves_template_gender_with_appearance(self):
        tree = ast.parse((ROOT / 'tools/offline_bot_factory.py').read_text(encoding='utf-8'))
        expression = next(node.value for node in ast.walk(tree) if isinstance(node, ast.Assign)
                          and any(isinstance(target, ast.Name) and target.id == 'overrides' for target in node.targets)
                          and isinstance(node.value, ast.Dict))
        values = dict(new_guid=100, current_account=SimpleNamespace(id=7), name='Clone', race=4,
                      level=60, money=12345, rng=SimpleNamespace(randint=lambda low, high: low),
                      sql_quote=lambda value: "'" + value + "'")
        overrides = eval(compile(ast.Expression(expression), '<factory-overrides>', 'eval'), values)
        inherited_gender = int(overrides.get('gender', '1'))
        self.assertEqual(inherited_gender, 1)

    def test_installed_client_race_gender_combinations(self):
        directory = os.environ.get('COA_DBC_DIR')
        if not directory:
            self.skipTest('COA_DBC_DIR is required for the client appearance matrix')
        raw = (Path(directory) / 'CharSections.dbc').read_bytes()
        magic, count, fields, size, strings = struct.unpack_from('<4s4I', raw)
        self.assertEqual((magic, fields, size, len(raw)), (b'WDBC', 10, 40, 20 + count * size + strings))
        rows = []
        for offset in range(20, 20 + count * size, size):
            row = struct.unpack_from('<10I', raw, offset)
            rows.append((row[1], row[2], row[3], row[7], row[8], row[9]))
        for race in (1, 2, 3, 4, 5, 6, 7, 8, 10, 11):
            for gender in (0, 1):
                with self.subTest(race=race, gender=gender):
                    self.assert_compatible(self.clone(rows, race, gender), rows)


if __name__ == '__main__':
    suite = unittest.TestSuite([Appearance('test_clone_uses_compatible_appearance')]) \
        if os.environ.get('COA_APPEARANCE_REGRESSION') == '1' \
        else unittest.defaultTestLoader.loadTestsFromTestCase(Appearance)
    raise SystemExit(not unittest.TextTestRunner(verbosity=2).run(suite).wasSuccessful())
