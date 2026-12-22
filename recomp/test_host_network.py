"""Build profile checks independent of a player's ROM."""
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch
from recomp import host_network as network


class NetworkProfile(unittest.TestCase):
    def test_refuse_unreviewed_device(self):
        with self.assertRaisesRegex(ValueError, 'Wi-Fi device'):
            network.offline_bridge('new revision')

    def test_default_is_offline_and_full_sources_survive(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root/'src').mkdir()
            original = root/'src/wifi_net.cpp'
            original.write_text('original')
            cmake = ('add_subdirectory(vendor/melonds/net/libslirp EXCLUDE_FROM_ALL)\n'
                     'if(DEFINED ENV{RECOMP_UI_ROOT})\nendif()\n'
                     'add_executable(nds_runner\n    vendor/melonds/Wifi.cpp\n    '
                     + '\n    '.join(network.HOST_SOURCES) + ')\n'
                     'target_link_libraries(nds_runner PRIVATE nds_banks nds_support nds_armv4t slirp)')
            with patch.object(network, 'offline_bridge', return_value='offline'):
                result = network.configure(root, cmake)
            self.assertEqual(original.read_text(), 'original')
            self.assertEqual((root/'src/wifi_offline.cpp').read_text(), 'offline')
            self.assertIn('transports" OFF)', result)
            self.assertIn('if(RESCREENED_HOST_NETWORK)\nadd_subdirectory', result)
            full, offline = result.rsplit('if(RESCREENED_HOST_NETWORK)', 1)[1].split('else()')
            for path in network.HOST_SOURCES:
                self.assertIn(path, full)
                self.assertEqual(result.count(path), 1)
            self.assertIn('PRIVATE slirp)', full)
            self.assertIn('src/wifi_offline.cpp', offline)
            self.assertIn('vendor/melonds/Wifi.cpp', result)
            self.assertEqual(network.configure(root, result), result)
