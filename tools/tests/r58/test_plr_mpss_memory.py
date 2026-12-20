"""Offline regression and C11 negative tests. Opt in to local OTA tests via --ota."""
from pathlib import Path
import runpy
from struct import pack_into, unpack_from
import sys
import unittest

TOOLS = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(TOOLS))
import plr_c11_memory as c11

audit = runpy.run_path(str(TOOLS / 'check-plr-mpss-memory.py'))
ROOT = next(p for p in TOOLS.parents if (p / 'work/full74/fw/PlrPool.h').is_file())
OTA = '--ota' in sys.argv
if OTA:
    sys.argv.remove('--ota')


class PublicTests(unittest.TestCase):
    def test_disabled_assignment(self):
        check = audit['checked_assignment']
        disabled = {audit['DISABLED']}
        self.assertEqual(check(3, 1, disabled), ('dsm_partition_1_mem',))
        for pair in [(3, 2), (3, 0), (3, 3), (4, 1), (2, 1)]:
            with self.subTest(pair=pair), self.assertRaises(ValueError):
                check(*pair, disabled)

    def test_dma32(self):
        check = audit['check_dma32']
        check(0xfffff000, 4096)
        for interval in [(0xfffff000, 4097), (0, 4096), (0x8c0004000, 4096),
                         (0x84a00000, 4096), (0x89b00000, 4096), (0x8aa00000, 4096),
                         (0x99500000, 4096), (0x99590000, 4096)]:
            with self.subTest(interval=interval), self.assertRaises(ValueError):
                check(*interval)
        # Model a separately held low buffer. Never reuse the audio heap.
        with self.assertRaises(ValueError):
            check(0xbf100000, 4096, [(0xbf000000, 3 << 20)])

    def test_pas_sequence(self):
        order = audit['ORDER']
        verify = audit['verify_order']
        verify(order)
        for index in range(len(order)):
            with self.subTest(index=index), self.assertRaises(ValueError):
                verify(order[:index] + order[index + 1:])
        swapped = list(order)
        swapped[5], swapped[8] = swapped[8], swapped[5]
        with self.assertRaises(ValueError):
            verify(swapped)

    def test_volume_plan(self):
        blocks = list(audit['wire_plan'](ROOT / audit['FW']))
        self.assertEqual(len(blocks), 8262)
        self.assertEqual(sum(row[2] for row in blocks), 8659980407)
        self.assertEqual(set(row[0] for row in blocks), set(range(38)))
        self.assertTrue(all(len(bytes.fromhex(row[-1])) == 32 for row in blocks))

    def test_vendor_layout(self):
        data = bytearray(120)
        pack_into('<I', data, 0, 421)
        pack_into('<II', data, 36, 4, 38)
        pack_into('<IIB3xIB', data, 96, 3, 1, 0, 15, 1)
        self.assertEqual(c11.decode_resource(data)['assign_count'], 1)
        for i in (0, 24, 32, 36, 40, 44, 96, 100, 104, 108, 112):
            with self.subTest(index=i), self.assertRaises(ValueError):
                changed = data.copy()
                changed[i] ^= 1
                c11.decode_resource(changed)

    def test_short_inputs(self):
        for fn in [c11.vendor_descriptor, c11.validate_bundle]:
            with self.assertRaises(ValueError):
                fn(bytes(64))


@unittest.skipUnless(OTA, 'requires --ota and the local C11 full OTA')
class C11Tests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.module = c11.vendor_module(c11.read_partition(ROOT, 'vendor_dlkm'))
        cls.files = c11.firmware_files(c11.read_partition(ROOT, 'modem'))
        cls.data, cls.images = c11.make_bundle(cls.files)

    def test_assignment_and_match(self):
        self.assertEqual(c11.vendor_descriptor(self.module)['assign_count'], 1)
        changed = self.module.replace(b'qcom,alor-modem-pas', b'qcom,alor-other-pas', 1)
        with self.assertRaises(ValueError):
            c11.vendor_descriptor(changed)

    def test_exact_limits(self):
        check = c11.inspect_mdt
        self.assertEqual(self.images['modem']['spare'], 0)
        self.assertEqual(self.images['modem_dtb']['page_span'], 86016)
        self.assertEqual(self.images['ipa_fws']['page_span'], 36864)
        self.assertNotIn('modem.b26', self.files)
        for name, info in self.images.items():
            check(name, self.files, info['page_span'])
            with self.subTest(name=name), self.assertRaises(ValueError):
                check(name, self.files, info['page_span'] - 1)

    def test_elf_rejection(self):
        # Shift or enlarge the real C11 tail by one byte. Also try overlap, bad class and missing flags.
        for offset, value in [(52 + 26 * 32 + 12, 0x981ff001), (52 + 26 * 32 + 20, 4097),
                              (52 + 2 * 32 + 12, 0x8aa00000), (52 + 32 + 16, 4097),
                              (52 + 32 + 24, 0), (4, 2)]:
            with self.subTest(offset=offset), self.assertRaises(ValueError):
                mdt = self.files['modem.mdt'].copy()
                pack_into('<I', mdt, offset, value)
                # Keep b00 identical so the geometric checks, not duplicate mismatch, decide.
                files = dict(self.files, **{'modem.mdt': mdt, 'modem.b00': mdt[:948]})
                c11.inspect_mdt('modem', files, 0xd800000)

    def test_segment_rejection(self):
        for name, data in [('modem.b26', bytes(4096)), ('modem.b27', bytes(6444)),
                           ('modem.b01', self.files['modem.b01'][:-1])]:
            with self.subTest(name=name), self.assertRaises(ValueError):
                c11.make_bundle(dict(self.files, **{name: data}))

    def test_bundle(self):
        good = c11.validate_bundle(self.data)
        self.assertEqual((len(self.files), good['member_count'], good['member_bytes']), (38, 32, 66026143))
        for i in (0, 8, 12, 16, 24, 32, 64, 80, 88, 96, 3000, 4096, -1):
            self.data[i] ^= 1
            try:
                with self.subTest(index=i), self.assertRaises(ValueError):
                    c11.validate_bundle(self.data)
            finally:
                self.data[i] ^= 1
        with self.assertRaises(ValueError):
            c11.validate_bundle(memoryview(self.data)[:-1])

    def test_mutated_chunk_and_local_digest(self):
        data = self.data.copy()
        offset, n = unpack_from('<QQ', data, 80)
        data[offset] ^= 1
        data[96:128] = c11.sha256(data[offset:offset + n]).digest()
        with self.assertRaisesRegex(ValueError, 'bundle pin'):
            c11.validate_bundle(data)


if __name__ == '__main__':
    unittest.main()
