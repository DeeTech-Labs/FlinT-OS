import importlib.util
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location(
    "check_install_responsiveness", ROOT / "tools/check_install_responsiveness.py"
)
check = importlib.util.module_from_spec(spec)
spec.loader.exec_module(check)


class InstallProgressTests(unittest.TestCase):
    def setUp(self):
        self.report = {"logic_count_before_commit": 100}

    def monitor(self, samples, *, after_commit=None, separate_read=False):
        # Replay the probe sequence without connecting to a device. None is
        # the diagnostics decoder's result when install_active is clear.
        methods = {"install_commit": 1, "info": 2, "diagnostics": 3}
        sent = []

        def send(method):
            sent.append(method)
            return len(sent)

        def reply(request_id, sample=None):
            payload = b"" if sample is None else str(sample).encode()
            return True, methods[sent[request_id - 1]], request_id, b"\0\0" + payload

        def batches():
            yield [reply(2)]  # info triggers diagnostics followed by another info
            for sample in samples:
                yield [reply(len(sent) - 1, sample), reply(len(sent))]
            tail = [reply(len(sent) - 1, after_commit), reply(len(sent))]
            if separate_read:
                yield [reply(1)]
                yield tail
            else:
                yield [reply(1), *tail]

        stream = batches()
        check.monitor_commit(send, lambda: next(stream), methods,
                             lambda payload: int(payload) if payload else None, self.report)
        self.assertEqual(self.report["info_during_commit"], len(samples) + 1)

    def test_single_or_missing_active_sample_is_inconclusive(self):
        for samples in ([], [None], [101], [None, 101, None]):
            with self.subTest(samples=samples):
                with self.assertRaisesRegex(RuntimeError, "Inconclusive.*two active"):
                    self.monitor(samples)
                self.assertFalse(self.report["lua_advanced_during_commit"])
                self.assertEqual(self.report["logic_counts_during_commit"],
                                 [n for n in samples if n is not None])

    def test_advance_before_commit_does_not_count(self):
        with self.assertRaisesRegex(RuntimeError, "No logic_count increase"):
            self.monitor([101, 101])
        self.assertEqual(self.report["logic_counts_during_commit"], [101, 101])
        self.assertFalse(self.report["lua_advanced_during_commit"])

    def test_growth_between_active_samples_succeeds(self):
        for samples in ([101, 102], [101, 101, 102, 102], [0, 1]):
            with self.subTest(samples=samples):
                self.monitor(samples)
                self.assertTrue(self.report["lua_advanced_during_commit"])
                self.assertEqual(self.report["logic_counts_during_commit"], samples)

    def test_counter_reset_is_inconclusive(self):
        with self.assertRaisesRegex(RuntimeError, "Inconclusive.*decreased"):
            self.monitor([101, 99, 102])
        self.assertFalse(self.report["lua_advanced_during_commit"])

    def test_commit_ack_closes_sampling_even_inside_a_read(self):
        for separate in (False, True):
            with self.subTest(separate_read=separate):
                with self.assertRaisesRegex(RuntimeError, "Inconclusive.*two active"):
                    self.monitor([101], after_commit=102, separate_read=separate)
                self.assertEqual(self.report["logic_counts_during_commit"], [101])
                self.assertFalse(self.report["lua_advanced_during_commit"])


if __name__ == "__main__":
    unittest.main()
