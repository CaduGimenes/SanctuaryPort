from paths import ROOT
import sys
import unittest
from unittest import mock

sys.path.insert(0, str(ROOT))
import run

BUNDLE = '/tmp/.mount_x/usr/lib'


class BundleLibsTests(unittest.TestCase):
    """#148: the AppImage's bundled libraries reach sanctuary-probe only, never host programs."""

    def test_without_bundle(self):
        self.assertEqual(run.without_bundle_libs(BUNDLE, BUNDLE), '')
        self.assertEqual(run.without_bundle_libs(f'{BUNDLE}/:/opt/mesa::/x', BUNDLE), '/opt/mesa:/x')
        self.assertEqual(run.without_bundle_libs(None, BUNDLE), '')

    @mock.patch.object(run, 'WINDOWS', False)
    def test_probe_gets_the_bundle_first(self):
        env = {'SANCTUARY_BUNDLE_LIBS': BUNDLE, 'LD_LIBRARY_PATH': '/opt/mesa', 'HOME': '/h'}
        own = run.own_program_env(env)
        self.assertEqual(own['LD_LIBRARY_PATH'], f'{BUNDLE}:/opt/mesa')
        self.assertEqual(own['HOME'], '/h')
        self.assertEqual(env['LD_LIBRARY_PATH'], '/opt/mesa')  # the caller's copy is untouched
        self.assertEqual(run.own_program_env({'SANCTUARY_BUNDLE_LIBS': BUNDLE})['LD_LIBRARY_PATH'], BUNDLE)

    @mock.patch.object(run, 'WINDOWS', False)
    def test_outside_a_bundle_the_environment_is_inherited(self):
        self.assertIsNone(run.own_program_env({'LD_LIBRARY_PATH': '/opt/mesa'}))

    @mock.patch.object(run, 'WINDOWS', False)
    def test_a_restart_leaves_the_bundle(self):
        env = {'SANCTUARY_BUNDLE_LIBS': BUNDLE, 'LD_LIBRARY_PATH': f'{BUNDLE}:/opt/mesa'}
        run.leave_bundle_libs(env)
        self.assertEqual(env['LD_LIBRARY_PATH'], '/opt/mesa')
        env = {'SANCTUARY_BUNDLE_LIBS': BUNDLE, 'LD_LIBRARY_PATH': BUNDLE}
        run.leave_bundle_libs(env)
        self.assertNotIn('LD_LIBRARY_PATH', env)


if __name__ == '__main__':
    unittest.main()
