import unittest

from boot.ltp_regressions import inspect_case


class RegressionTest(unittest.TestCase):
    def test_case_boundaries(self):
        summary = 'Summary:\npassed   6\nfailed   0\nbroken   0\nskipped  0\nwarnings 0\n'
        for code, timeout, text, state in [
                (0, False, summary, 'matched'),
                (0, False, '', 'unverified'),
                (0, False, summary.replace('6', '5'), 'summary-changed'),
                (1, False, summary, 'nonzero'),
                (137, True, 'TIMEOUT LTP CASE move_mount01\n', 'timeout'),
                (0, True, summary, 'log-mismatch')]:
            with self.subTest(state=state):
                tag = 'move_mount01'
                report = {'cases': [dict(name=tag, exit=code, timed_out=timeout)]}
                block = f'RUN LTP CASE {tag}\n{text}FAIL LTP CASE {tag} : {code}\n'
                body = block + 'RUN LTP CASE move_mount02\n' + summary
                self.assertEqual(inspect_case(body, report, tag, 6)[0], state)
                self.assertEqual(inspect_case(block * 2, report, tag, 6)[0],
                                 'missing-or-duplicate')


if __name__ == '__main__':
    unittest.main()
