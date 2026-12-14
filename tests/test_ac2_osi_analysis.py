# SPDX-License-Identifier: GPL-3.0-or-later
import importlib.util
from pathlib import Path
import unittest

spec = importlib.util.spec_from_file_location('ac2_osi_analysis', Path(__file__).resolve().parents[1] / 'tools/analyze-ac2-osi.py')
analysis = importlib.util.module_from_spec(spec)
spec.loader.exec_module(analysis)


class AnalysisTest(unittest.TestCase):
    def test_cumulative_log_sessions_do_not_merge_reused_serials(self):
        text = '\n'.join([
            'PWUBI t=1 tid=008c orbit_r2 OSI open serial=1 game_handle=00000484 (DIAGNOSTIC)',
            'PWUBI t=2 tid=008c orbit_r2 OSI frame=1 id=1 flags=0 bytes=16 payload=0000000070d4e5050000000070d4e546 (no reply)',
            'PWUBI t=5002 tid=00c0 orbit_r2 Update calls=150 in 5000 ms osi_open=1 frames=1',
            'PWUBI t=6000 tid=008c orbit_r2 OSI open serial=1 game_handle=00000484 (DIAGNOSTIC)',
            'PWUBI t=6001 tid=008c orbit_r2 OSI frame=1 id=1 flags=0 bytes=16 payload=0 (no reply)'])
        sessions = analysis.osi_sessions(text)
        self.assertEqual(len(sessions), 2)
        self.assertEqual(sessions[0]['frames'][0]['pair'], ['0000000070d4e505', '0000000070d4e546'])
        self.assertEqual(sessions[0]['after_last_frame']['update_calls_per_second'], 30)
        self.assertFalse(sessions[1]['frames'][0]['payload_complete'])
        self.assertNotIn('pair', sessions[1]['frames'][0])

    def test_relocation_and_incomplete_dump_do_not_create_false_comparison(self):
        def sample(address, complete=True):
            return '\n'.join(['PWDUMP begin age_ms=0',
                'PWDUMP thread=00ac x86 eip=7bedd6d0 esp=1000 ebp=2000',
                f'PWDUMP thread=00ac x86 frame 0 ret={address:x} ebp=2000',
                *(['PWDUMP end threads=1'] if complete else [])])
        result = analysis.thread_dumps(sample(0xa0c34db) + '\n' + sample(0xa0c34fc) + '\n' + sample(0, False), 0x8e20000, 0x2190000)
        comparison = result['last_complete_comparison'][0]
        self.assertTrue(comparison['same_saved_x86'])
        self.assertFalse(comparison['same_return_frames'])
        self.assertEqual(comparison['before_game_rvas'], ['12a34db'])
        self.assertEqual(comparison['after_game_rvas'], ['12a34fc'])
        self.assertFalse(result['samples'][-1]['complete'])

    def test_missing_evidence_is_not_normal_waits(self):
        result = analysis.analyze('', '')
        self.assertIsNone(result['game_base'])
        self.assertEqual(result['osi_sessions'], [])
        self.assertEqual(result['thread_dumps']['last_complete_comparison'], [])


if __name__ == '__main__':
    unittest.main()
