# SPDX-License-Identifier: BSD-2-Clause-Patent
import sys
from pathlib import Path
from struct import pack_into
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
import plr_ipa as ipa


class IPATest(unittest.TestCase):
    def setUp(self):
        self.labels = {i: ('IPA_CLIENT_APPS_WAN_' + name).encode() for i, name in ipa.NAMES.items()}
        self.data = bytearray(24*134*52)
        for i in self.labels:
            record = (23*134+i)*52
            pack_into('<I', self.data, record, 1)
            if i in ipa.EXPECTED:
                pack_into('<7I', self.data, record+20, *ipa.EXPECTED[i])

    def test_layout(self):
        rows = ipa.select(self.data, self.labels)
        self.assertEqual((rows['PROD']['pipe'], rows['CONS']['channel']), (2, 1))

    def test_not_unique(self):
        self.data[:134*52] = self.data[-134*52:]
        with self.assertRaises(ValueError):
            ipa.select(self.data, self.labels)

    def test_wrong_name(self):
        self.labels[34] = self.labels[35]
        with self.assertRaises(ValueError):
            ipa.select(self.data, self.labels)

    def test_truncated(self):
        for n in (0, 1, 52, len(self.data)-1):
            with self.assertRaises(ValueError):
                ipa.select(self.data[:n], self.labels)

    def test_wrong_channel(self):
        self.data[(23*134+34)*52+24] ^= 1
        with self.assertRaises(ValueError):
            ipa.select(self.data, self.labels)

    def test_bad_image(self):
        for f in (ipa.inspect, ipa.module):
            with self.assertRaises(ValueError):
                f(bytes(128))


if __name__ == '__main__':
    unittest.main()
