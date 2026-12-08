import json
import re
import tempfile
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path

import paths  # noqa: F401 (puts scripts/ on sys.path)
import game_profiles
import graphics_options as g
import patches


class GraphicsOptionsTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.ini = Path(self.temp.name) / 'sanctuary.ini'
        self.state = Path(self.temp.name) / 'state.json'

    def tearDown(self):
        self.temp.cleanup()

    def test_defaults_and_invalid_values(self):
        self.ini.write_text(
            'render_resolution=8K\nengine_fps=90\nstale_readback=yes\n',
            encoding='utf-8',
        )
        options, reverted = g.prepare(self.ini, self.state)
        self.assertFalse(reverted)
        self.assertEqual(
            options,
            {
                'render_resolution': 'native',
                'engine_fps': '120',
                'deferred_readback': '1',
                'stale_readback': '1',
                'async_shaders': '1',
            },
        )

    def test_corrupt_state_file_preserves_current_settings(self):
        self.ini.write_text(
            'render_resolution=1440p\nengine_fps=240\n',
            encoding='utf-8',
        )
        self.state.write_text('{invalid json', encoding='utf-8')

        options, reverted = g.prepare(self.ini, self.state)

        self.assertFalse(reverted)
        self.assertEqual(options['render_resolution'], '1440p')
        self.assertEqual(options['engine_fps'], '240')

    def test_corrupt_state_file_preserves_current_settings(self):
        self.ini.write_text('render_resolution=1440p\nengine_fps=240\n', encoding='utf-8')
        self.state.write_text('{invalid json', encoding='utf-8')

        options, reverted = g.prepare(self.ini, self.state)

        self.assertFalse(reverted)
        self.assertEqual(options['render_resolution'], '1440p')
        self.assertEqual(options['engine_fps'], '240')

    def test_write_keys_keeps_other_lines(self):
        self.ini.write_text(
            '# comment\nshow_fps=1\nengine_fps=60\n',
            encoding='utf-8',
        )
        g.write_keys(self.ini, {'engine_fps': '240', 'vsync': '0'})
        self.assertEqual(
            self.ini.read_text(encoding='utf-8'),
            '# comment\nshow_fps=1\nengine_fps=240\nvsync=0\n',
        )

    def test_unconfirmed_restart_is_tried_once_then_reverted(self):
        self.ini.write_text(
            'render_resolution=1440p\nengine_fps=120\n',
            encoding='utf-8',
        )
        good, _ = g.prepare(self.ini, self.state)
        g.write_keys(
            self.ini,
            {
                'render_resolution': '4K',
                'engine_fps': '240',
                'restart_unconfirmed': '1',
            },
        )

        tried, reverted = g.prepare(self.ini, self.state)
        self.assertFalse(reverted)
        self.assertEqual(
            (tried['render_resolution'], tried['engine_fps']),
            ('4K', '240'),
        )

        back, reverted = g.prepare(self.ini, self.state)
        self.assertTrue(reverted)
        self.assertEqual(back, good)

        ini = g.read_ini(self.ini)
        self.assertEqual(
            (ini['render_resolution'], ini['restart_unconfirmed']),
            ('1440p', '0'),
        )

    def test_confirmed_restart_becomes_the_last_good(self):
        g.prepare(self.ini, self.state)
        g.write_keys(
            self.ini,
            {'engine_fps': '240', 'restart_unconfirmed': '1'},
        )
        g.prepare(self.ini, self.state)
        g.write_keys(self.ini, {'restart_unconfirmed': '0'})
        g.prepare(self.ini, self.state)

        self.assertEqual(
            json.loads(self.state.read_text())['last_good']['engine_fps'],
            '240',
        )

    def test_patch_names(self):
        launcher = [
            'Bug Fix - Texture Corruption Fix',
            'Frame Rate Patch - 120 FPS',
            'Skip Any Video With X Button',
        ]
        options = g.startup_options(
            {'render_resolution': '1440p', 'engine_fps': '240'}
        )
        self.assertEqual(
            g.patch_names(launcher, options),
            [
                'Skip Any Video With X Button',
                'Resolution Patch - 1440p',
                'Frame Rate Patch - 240 FPS',
            ],
        )

        native = g.startup_options({'engine_fps': '60'})
        self.assertEqual(
            g.patch_names(
                ['Resolution Patch - 4K', 'Skip Any Video With X Button'],
                native,
            ),
            ['Skip Any Video With X Button'],  # native: no resolution patch, no texture fix added
        )

    def test_resolution_labels_show_the_size_and_aspect_ratio(self):
        self.assertEqual(g.resolution_label('native'), 'Native · 1920 × 1080 · 16:9')
        self.assertEqual(g.resolution_label('480p'), '480p · 854 × 480 · 16:9')
        self.assertEqual(g.resolution_label('900p'), '900p · 1600 × 900 · 16:9')
        self.assertEqual(g.resolution_label('3440x1440'), '3440 × 1440 · 21:9 (beta)')
        self.assertEqual(g.resolution_label('5120x1440'), '5120 × 1440 · 32:9 (beta)')
        self.assertEqual(g.resolution_label('2560x1600'), '2560 × 1600 · 16:10 (beta)')
        self.assertEqual(g.resolution_label('1280x800'), '1280 × 800 · 16:10')  # the Steam Deck's screen, tested
        self.assertEqual(g.resolution_label('1280x960'), '1280 × 960 · 4:3')
        self.assertEqual(g.resolution_label('1920x1440'), '1920 × 1440 · 4:3 (beta)')
        self.assertEqual(g.resolution_label('3840x1080'), '3840 × 1080 · 32:9')  # a mod's size, not beta
        self.assertEqual(g.resolution_label('1600x1200'), '1600 × 1200 · 4:3')
        self.assertEqual(g.resolution_label('custom'), 'custom')
        # Every ultrawide and 16:10 size is beta; the 16:9 ones are not.
        self.assertEqual([r for r in g.RESOLUTIONS if g.resolution_label(r).endswith('(beta)')],
                         list(g.BETA_RESOLUTIONS))

    def test_resolutions_of_enabled_mods(self):
        # A mod's "Resolution Patch - <size>" is a render resolution only while its mod is on.
        self.assertEqual(g.resolutions(), g.RESOLUTIONS)
        self.assertEqual(g.resolutions(['3840x1080', '4K']), g.RESOLUTIONS + ('3840x1080',))
        # Without its mod a size is still a free render size when custom_resolution accepts it (run.py
        # applies it where the game has the parameterised Resolution Patch); an odd one is native.
        ini = {'render_resolution': '3840x1080', 'engine_fps': '60'}
        self.assertEqual(g.startup_options(ini)['render_resolution'], '3840x1080')
        self.assertEqual(g.startup_options({'render_resolution': '3841x1080'})['render_resolution'], 'native')
        options = g.startup_options(ini, ['3840x1080'])
        self.assertEqual(options['render_resolution'], '3840x1080')
        self.assertEqual(g.patch_names(['Bug Fix - Texture Corruption Fix'], options), ['Resolution Patch - 3840x1080'])

    def test_a_confirmed_mod_resolution_is_restored_while_its_mod_is_on(self):
        with tempfile.TemporaryDirectory() as folder:
            ini, state = Path(folder) / 'sanctuary.ini', Path(folder) / 'state.json'
            g.write_keys(ini, {'render_resolution': '3840x1080', 'engine_fps': '60'})
            tried, _ = g.prepare(ini, state, ['3840x1080'])
            self.assertEqual(tried['render_resolution'], '3840x1080')
            g.write_keys(ini, {'render_resolution': '4K', 'restart_unconfirmed': '1'})
            self.assertEqual(g.prepare(ini, state, ['3840x1080'])[0]['render_resolution'], '4K')  # attempt
            options, reverted = g.prepare(ini, state, ['3840x1080'])  # the restart never confirmed
            self.assertTrue(reverted)
            self.assertEqual(options['render_resolution'], '3840x1080')

    def test_engine_rate_100_for_100hz_displays(self):
        self.assertIn(100, g.ENGINE_FPS)
        options = g.startup_options({'render_resolution': 'native', 'engine_fps': '100'})
        self.assertEqual(options['engine_fps'], '100')
        self.assertEqual(g.patch_names(['Bug Fix - Texture Corruption Fix'], options),
                         ['Bug Fix - Texture Corruption Fix', 'Frame Rate Patch - 100 FPS'])
        self.assertEqual(g.startup_options({'engine_fps': '90'})['engine_fps'], '120')  # not a choice: the default

    def test_applied_engine_fps(self):
        self.assertEqual(
            g.applied_engine_fps(
                ['Skip Any Video With X Button', 'Frame Rate Patch - 240 FPS']
            ),
            240,
        )
        self.assertEqual(
            g.applied_engine_fps(['Frame Rate Patch - 120 FPS']),
            120,
        )
        self.assertEqual(
            g.applied_engine_fps(['Frame Rate Patch - 100 FPS']),
            100,
        )
        self.assertEqual(
            g.applied_engine_fps(['Bug Fix - Texture Corruption Fix']),
            60,
        )
        self.assertEqual(g.applied_engine_fps([]), 60)

    def test_environment(self):
        env = g.environment(
            g.startup_options({'stale_readback': '0'})
        )
        self.assertEqual(
            env,
            {
                'SANCTUARY_DEFERRED_READBACK': '1',
                'SANCTUARY_STALE_READBACK': '0',
                'SANCTUARY_ASYNC_SHADERS': '1',
            },
        )


class FrameLimiterTest(unittest.TestCase):
    """Diablo III's Graphics > Frame rate: the game's own frame limiter (patches/Diablo_III.xml)."""

    def test_choice_and_patch(self):
        self.assertEqual(g.frame_rate({}), '60')
        self.assertEqual(g.frame_rate({'frame_rate': '120'}), '120')
        self.assertEqual(g.frame_rate({'frame_rate': '144'}), '144')  # any rate from 30 to 199
        self.assertEqual(g.frame_rate({'frame_rate': '29'}), '60')
        self.assertEqual(g.frame_rate({'frame_rate': 'fast'}), '60')
        self.assertEqual(g.limiter_patch('144'), 'Frame Limiter - 144 FPS')
        self.assertEqual(g.limiter_patch('045'), 'Frame Limiter - 45 FPS')
        self.assertEqual(g.frame_rate({'fps_limit': '30'}), '30')  # the old row's 30
        self.assertEqual(g.frame_rate({'fps_limit': '0'}), '60')
        self.assertEqual(g.frame_rate({'fps_limit': '30', 'frame_rate': '0'}), '0')
        self.assertIsNone(g.limiter_patch('60'))
        self.assertEqual(g.limiter_patch('30'), 'Frame Limiter - 30 FPS')
        self.assertEqual(g.limiter_patch('90'), 'Frame Limiter - 90 FPS')
        self.assertEqual(g.limiter_patch('120'), 'Frame Limiter - 120 FPS')
        self.assertEqual(g.limiter_patch('0'), 'Frame Limiter - Unlimited')

    def test_environment(self):
        # The game's own 60: immediate flips held to 60, not the 60 Hz vblank tick (GitHub #29).
        self.assertEqual(g.limiter_environment([]), {'SANCTUARY_VBLANK_HZ': '0', 'SANCTUARY_FPS_LIMIT': '60'})
        self.assertEqual(g.limiter_environment(['Frame Limiter - 30 FPS']), {'SANCTUARY_FPS_LIMIT': '0'})
        # GitHub #94: 90 Hz screens (Steam Deck OLED).
        self.assertEqual(g.limiter_environment(['Frame Limiter - 90 FPS']),
                         {'SANCTUARY_VBLANK_HZ': '0', 'SANCTUARY_FPS_LIMIT': '90'})
        self.assertEqual(g.limiter_environment(['Resolution Patch - 4K', 'Frame Limiter - 120 FPS']),
                         {'SANCTUARY_VBLANK_HZ': '0', 'SANCTUARY_FPS_LIMIT': '120'})
        # 200 FPS (Frame Limiter - Unlimited): immediate flips too, up to one per 480 Hz tick as before (0 would wait for the tick).
        self.assertEqual(g.limiter_environment(['Frame Limiter - Unlimited']),
                         {'SANCTUARY_VBLANK_HZ': '0', 'SANCTUARY_FPS_LIMIT': '480'})

    def test_each_choice_has_a_patch_for_both_executables(self):
        found = patches.preset_patches(Path(__file__).resolve().parent.parent / 'patches' / 'Diablo_III.xml', '01.47')
        for rate in ('30', '90', '120', '0'):
            name = g.limiter_patch(rate)
            self.assertEqual(len(found[name]), 2, name)

    def test_200_fps_is_the_limiter_that_does_not_wait_plus_the_raised_foreground_cap(self):
        cap, top = g.FOREGROUND_CAP_PATCH, ['Event: Pandemonium', g.limiter_patch('0')]
        self.assertEqual(g.foreground_cap_names(top), top + [cap])
        self.assertEqual(g.foreground_cap_names(top + [cap]), top + [cap])
        # At 30, 60 and 120 FPS the first limiter waits longer: nothing to raise, nothing applied,
        # also when the list (SANCTUARY_PATCHES) names it.
        for rate in ('30', '60', '120'):
            names = [n for n in [g.limiter_patch(rate)] if n]
            self.assertEqual(g.foreground_cap_names(names + [cap]), names, rate)
        # Other patches chosen for the same start stay, whatever comes after the limiter.
        self.assertEqual(g.foreground_cap_names(top + ['Offline Seasons - Season 30']),
                         top + ['Offline Seasons - Season 30', cap])
        # The stored value stays 0 (the former Unlimited); 200, the name the launcher shows, reads
        # as 0 (--set frame_rate=200). Either way 200 FPS has the cap.
        for ini in ({'frame_rate': '0'}, {'frame_rate': '200'}):
            self.assertEqual(g.frame_rate(ini), '0', ini)
            self.assertEqual(g.foreground_cap_names([g.limiter_patch(g.frame_rate(ini))]), [top[1], cap], ini)
        self.assertEqual(g.frame_rate({'frame_rate': '241'}), '60')  # not a choice: the default
        xml = (Path(__file__).resolve().parent.parent / 'patches' / 'Diablo_III.xml').read_text(encoding='utf-8')
        self.assertEqual(xml.count(f'Name="{cap}"'), 1)

    def test_240_fps_takes_the_faster_cap_and_the_cloth_step(self):
        # GitHub #123: 240 Hz screens. A choice of its own and any free rate from 201 to 240.
        fast = [g.FAST_FOREGROUND_CAP_PATCH, g.CLOTH_STEP_PATCH]
        self.assertIn('240', g.FRAME_RATES)
        for value, rate in (('240', '240'), ('201', '201'), ('230', '230')):
            self.assertEqual(g.frame_rate({'frame_rate': value}), rate)
            limiter = g.limiter_patch(rate)
            self.assertEqual(limiter, f'Frame Limiter - {rate} FPS')
            # Whatever the list named: never the 200 cap with them.
            self.assertEqual(g.foreground_cap_names([limiter, g.FOREGROUND_CAP_PATCH]), [limiter] + fast)
            self.assertEqual(g.limiter_environment([limiter]),
                             {'SANCTUARY_VBLANK_HZ': '0', 'SANCTUARY_FPS_LIMIT': rate})
        self.assertEqual(g.frame_rate({'frame_rate': '241'}), '60')
        # 200 and below keep what they had.
        self.assertEqual(g.foreground_cap_names([g.limiter_patch('0')] + fast),
                         [g.limiter_patch('0'), g.FOREGROUND_CAP_PATCH])
        self.assertEqual(g.foreground_cap_names(['Frame Limiter - 120 FPS'] + fast), ['Frame Limiter - 120 FPS'])
        self.assertEqual(g.frame_wait(240), 4170)
        self.assertEqual(g.frame_rate_label(['Frame Limiter - 240 FPS'] + fast), '240 FPS')
        self.assertEqual(g.frame_rate_label(['Frame Limiter - 240 FPS']),
                         f'about 143 FPS ({g.FAST_FOREGROUND_CAP_PATCH} not found in this eboot.bin)')
        # No Preset of its own: the free rate's formula, as 144.
        presets = patches.preset_choices(FreeValuesTest.XML, '01.47')
        self.assertEqual(g.free_value_names(['Frame Limiter - 240 FPS', 'Frame Limiter - 200 FPS'], presets),
                         {'Frame Limiter - 240 FPS'})
        self.assertEqual(g.with_values(['Frame Limiter - 240 FPS'], presets)[1], {'frame_wait': '4170'})

    def test_the_log_and_the_menu_name_the_rate_that_was_applied(self):
        cap = g.FOREGROUND_CAP_PATCH
        self.assertEqual(g.frame_rate_label([]), '60 FPS')
        self.assertEqual(g.frame_rate_label(['Frame Limiter - 30 FPS']), '30 FPS')
        self.assertEqual(g.frame_rate_label(['Resolution Patch - 4K', 'Frame Limiter - 120 FPS']), '120 FPS')
        self.assertEqual(g.frame_rate_label(['Frame Limiter - Unlimited', cap]), '200 FPS')
        # An eboot.bin without the cap's signature: the game's own 150 setting still limits it.
        self.assertEqual(g.frame_rate_label(['Frame Limiter - Unlimited']),
                         f'about 143 FPS ({cap} not found in this eboot.bin)')


class FreeValuesTest(unittest.TestCase):
    """Any frame rate from 30 to 200 and any sane render size in sanctuary.ini or --set: the parameterised
    Frame Limiter and Resolution Patch take values worked out by the same formulas as the presets."""

    XML = Path(__file__).resolve().parent.parent / 'patches' / 'Diablo_III.xml'

    def test_custom_resolution_limits(self):
        self.assertEqual(g.custom_resolution('1700x956'), (1700, 956))
        self.assertEqual(g.custom_resolution('7680x4320'), (7680, 4320))
        for bad in ('1701x956', '1700x957', '638x360', '640x358', '7682x4320', '1000x2000', '5000x1000',
                    'native', '1440p', 'x', '1700x', '1700x956x2', '-1700x956', ' 1700x956', None):
            self.assertIsNone(g.custom_resolution(bad), bad)

    def test_free_rate(self):
        presets = patches.preset_choices(self.XML, '01.47')
        names, values, chosen_as = g.with_values(['Frame Limiter - 144 FPS', 'Event: Pandemonium'], presets)
        self.assertEqual(names, ['Frame Limiter', 'Event: Pandemonium'])
        self.assertEqual(values, {'frame_wait': str(16683 * 60 // 144)})
        self.assertEqual(chosen_as, {'Frame Limiter': 'Frame Limiter - 144 FPS'})
        # The presets keep their own values (30 FPS: 33367).
        self.assertEqual(g.with_values(['Frame Limiter - 30 FPS'], presets)[1], {'frame_wait': '33367'})
        self.assertEqual(g.free_value_names(['Frame Limiter - 144 FPS', 'Frame Limiter - 120 FPS',
                                             'Frame Limiter - 250 FPS', 'Frame Limiter - 29 FPS'], presets),
                         {'Frame Limiter - 144 FPS'})
        self.assertEqual(g.limiter_environment(['Frame Limiter - 144 FPS']),
                         {'SANCTUARY_VBLANK_HZ': '0', 'SANCTUARY_FPS_LIMIT': '144'})
        self.assertEqual(g.limiter_environment(['Frame Limiter - 45 FPS']),
                         {'SANCTUARY_VBLANK_HZ': '0', 'SANCTUARY_FPS_LIMIT': '45'})
        self.assertEqual(g.frame_rate_label(['Frame Limiter - 144 FPS']), '144 FPS')
        # Above 120 the game's second limiter (about 143 FPS) is raised too.
        cap = g.FOREGROUND_CAP_PATCH
        self.assertEqual(g.foreground_cap_names(['Frame Limiter - 144 FPS']), ['Frame Limiter - 144 FPS', cap])
        self.assertEqual(g.foreground_cap_names(['Frame Limiter - 100 FPS', cap]), ['Frame Limiter - 100 FPS'])

    def test_free_size(self):
        presets = patches.preset_choices(self.XML, '01.47')
        names, values, chosen_as = g.with_values(['Resolution Patch - 1700x956'], presets)
        self.assertEqual(names, ['Resolution Patch'])
        self.assertEqual(values['render_width'], '1700')
        self.assertEqual(values['render_height'], '956')
        self.assertEqual(values['camera_aspect'], '0')  # 1.778: 16:9
        self.assertEqual(values['small_fonts'], '1')
        self.assertEqual(values['big_heap'], '1')
        # Near 16:9 but not it: the camera gets its own ratio.
        self.assertEqual(g.resolution_values('1800x1000')['camera_aspect'], '1')
        # Every preset still gets the values it names.
        for preset, (patch, preset_values) in presets.items():
            if patch == g.RESOLUTION_PATCH:
                self.assertEqual(g.with_values([preset], presets)[1], preset_values, preset)
        self.assertEqual(g.free_value_names(['Resolution Patch - 1700x956', 'Resolution Patch - 1701x956',
                                             'Resolution Patch - 1440p'], presets),
                         {'Resolution Patch - 1700x956'})
        # A file without the parameterised patch (another game's) offers no free size.
        self.assertEqual(g.free_value_names(['Resolution Patch - 1700x956', 'Frame Limiter - 144 FPS'], {}), set())
        # The PC render targets follow it: the reflection at half the size is a free value too.
        targets = g.render_target_names([], {'pc_render_targets': '1'}, '1700x956')
        self.assertIn('PC Render Targets - Reflection 850x478', targets)
        names, values, _ = g.with_values(targets, presets)
        self.assertIn(g.REFLECTION_PATCH, names)
        self.assertEqual((values['reflection_width'], values['reflection_height']), ('850', '478'))
        # The text size and render target patches follow the size.
        self.assertEqual(g.text_size_names([], '1700x956'), [g.TEXT_LAYOUT_PATCH])
        self.assertEqual(g.text_size_names([], '2000x1200'), [g.TEXT_LAYOUT_PATCH, g.TEXT_BOTH_SETS_PATCH])


class FixedScaleTest(unittest.TestCase):
    """Diablo III's Graphics > Dynamic resolution off: the game's own fixed 100% scale (patches/Diablo_III.xml)."""

    def test_the_slowed_gpu_clock_is_the_fallback_for_a_skipped_patch(self):
        self.assertIsNone(g.fixed_scale_fallback({'applied': ['Frame Limiter - 120 FPS', g.FIXED_SCALE_PATCH],
                                                  'skipped': {}}))
        self.assertEqual(g.fixed_scale_fallback({'applied': ['Frame Limiter - 120 FPS'],
                                                 'skipped': {g.FIXED_SCALE_PATCH: 'signature not found'}}),
                         'signature not found')
        self.assertEqual(g.fixed_scale_fallback(None), 'not applied')  # no report of the start


class GameMsaaTest(unittest.TestCase):
    """Diablo III's Graphics > Game MSAA: the scene's sample count (patches/Diablo_III.xml) and the
    averaging of its samples (SANCTUARY_MSAA_RESOLVE)."""

    def test_choice_patch_and_environment(self):
        self.assertEqual(g.msaa({}), '')
        for value in ('2', '4'):
            self.assertEqual(g.msaa({'msaa': value}), value)
        self.assertEqual(g.msaa({'msaa': '8'}), '')
        self.assertEqual(g.msaa({'msaa': '16'}), '')
        self.assertEqual(g.msaa({'msaa': 'on'}), '')
        # The game's own 2 samples need no patch; 4 does.
        self.assertIsNone(g.msaa_patch(''))
        self.assertIsNone(g.msaa_patch('2'))
        self.assertEqual(g.msaa_patch('4'), 'Game MSAA - 4x')
        # Off by default: the game's own copy of its scene stays as it is.
        self.assertEqual(g.msaa_environment(''), {})
        for value in ('2', '4'):
            self.assertEqual(g.msaa_environment(value), {'SANCTUARY_MSAA_RESOLVE': '1'})

    def test_each_count_has_one_patch(self):
        xml = (Path(__file__).resolve().parent.parent / 'patches' / 'Diablo_III.xml').read_text(encoding='utf-8')
        for value in ('4',):
            self.assertEqual(xml.count(f'Name="{g.msaa_patch(value)}"'), 1, value)


class RenderTargetsTest(unittest.TestCase):
    """Diablo III's Graphics > Effects > Sharper shadows and reflections (sanctuary.ini pc_render_targets)."""

    ON = {'pc_render_targets': '1'}
    PREFIX = 'PC Render Targets - '

    def test_the_option_decides_the_patches(self):
        chosen = ['Event: Darkening of Tristram', 'PC Render Targets - Shadow Map 2048']
        for ini in ({}, {'pc_render_targets': '0'}):
            self.assertEqual(g.render_target_names(chosen, ini, '4K', pro=True), ['Event: Darkening of Tristram'])
        chosen.append('PC Render Targets - Reflection 1280x720')
        self.assertEqual(g.render_target_names(chosen, self.ON, 'native'),
                         ['Event: Darkening of Tristram', 'PC Render Targets - Shadow Map 2048',
                          'PC Render Targets - Water and Fog 2048', 'PC Render Targets - PMA 2048',
                          'PC Render Targets - Reflection 960x540'])

    def test_the_parts_follow_the_render_size(self):
        def names(size, pro=False):
            return [n[len(self.PREFIX):] for n in g.render_target_names([], self.ON, size, pro)]
        self.assertEqual(names('900p'), ['Shadow Map 2048', 'Water and Fog 2048', 'PMA 2048'])
        self.assertEqual(names('720p'), ['Shadow Map 2048'])
        self.assertEqual(names('1280x800'), ['Shadow Map 2048'])
        for size in ('native', '720p', '1440p', '4K', '3440x1440'):
            self.assertEqual(names(size, pro=True),
                             ['Shadow Map 2048', 'Water and Fog 2048', 'PMA 2048', 'Reflection 1920x1080'], size)
        self.assertEqual(names('1440p')[-1], 'Reflection 1280x720')

    def test_no_target_goes_below_the_console_size(self):
        sizes = [g.resolution_size(name) for name in g.resolutions()] + [g.PRO_SIZE, (1366, 768), (1600, 1000)]
        for width, height in sizes:
            names = g.render_target_names([], self.ON, f'{width}x{height}')
            self.assertEqual(names[0], self.PREFIX + 'Shadow Map 2048')
            self.assertEqual(self.PREFIX + 'PMA 2048' in names, width > 1280, (width, height))
            self.assertEqual(self.PREFIX + 'Water and Fog 2048' in names, width > 1280, (width, height))
            reflections = [n for n in names if n.startswith(self.PREFIX + 'Reflection ')]
            half = (width // 2, height // 2)
            larger = half[0] >= 800 and half[1] >= 450 and half != (800, 450)
            self.assertEqual(reflections, [f'{self.PREFIX}Reflection {half[0]}x{half[1]}'] if larger else [],
                             (width, height))

    def test_the_file_has_exactly_the_entries_that_can_be_chosen(self):
        root = ET.parse(paths.ROOT / 'patches' / 'Diablo_III.xml').getroot()
        in_file = [m.get('Name') for m in root.iter('Metadata')
                   if m.get('Name').startswith(self.PREFIX) and not m.get('Params')]
        in_file += [name for name, found in patches.preset_patches(paths.ROOT / 'patches' / 'Diablo_III.xml',
                                                                     '01.47').items()
                    if name.startswith(self.PREFIX) for _ in found]
        sizes = game_profiles.DIABLO3['env']['SANCTUARY_ALLOWED_RESOLUTIONS'].split(';')
        chosen = {n for size in sizes for n in g.render_target_names([], self.ON, size)}
        chosen |= set(g.render_target_names([], self.ON, 'native', pro=True))
        self.assertEqual(sorted(set(in_file)), sorted(chosen))
        twice = sorted({n for n in in_file if in_file.count(n) > 1})
        self.assertEqual(twice, [self.PREFIX + 'Shadow Map 2048', self.PREFIX + 'Water and Fog 2048'])
        self.assertTrue(all(in_file.count(n) <= 2 for n in in_file))


class CoopEffectsTest(unittest.TestCase):
    """Diablo III's Graphics > Effects > Full effects in local co-op (sanctuary.ini coop_full_effects)."""

    def test_the_option_decides_the_patch(self):
        chosen = ['Event: Darkening of Tristram', g.COOP_EFFECTS]
        for ini in ({}, {'coop_full_effects': '0'}):
            self.assertEqual(g.coop_effects_names(chosen, ini), ['Event: Darkening of Tristram'])
        self.assertEqual(g.coop_effects_names(chosen, {'coop_full_effects': '1'}),
                         ['Event: Darkening of Tristram', 'Local Co-op Full Effects'])
        self.assertEqual(g.coop_effects_names([], {'coop_full_effects': '1'}), ['Local Co-op Full Effects'])


class PcCameraZoomTest(unittest.TestCase):
    """Diablo III's Graphics > Effects > PC camera zoom (sanctuary.ini pc_camera_zoom)."""

    def test_the_option_decides_the_patch(self):
        chosen = ['Event: Darkening of Tristram', g.PC_CAMERA_ZOOM]
        for ini in ({}, {'pc_camera_zoom': '0'}):
            self.assertEqual(g.pc_camera_zoom_names(chosen, ini), ['Event: Darkening of Tristram'])
        self.assertEqual(g.pc_camera_zoom_names(chosen, {'pc_camera_zoom': '1'}),
                         ['Event: Darkening of Tristram', 'PC Camera Zoom'])
        self.assertEqual(g.pc_camera_zoom_names([], {'pc_camera_zoom': '1'}), ['PC Camera Zoom'])

    def test_far_zoom_falls_back_to_the_pc_zoom(self):
        far = {'pc_camera_zoom': 'far'}
        self.assertEqual(g.pc_camera_zoom_names([g.PC_CAMERA_ZOOM], far, {g.FAR_CAMERA_ZOOM, g.PC_CAMERA_ZOOM}),
                         ['Far Camera Zoom'])
        self.assertEqual(g.pc_camera_zoom_names([g.FAR_CAMERA_ZOOM], far, {g.PC_CAMERA_ZOOM}), ['PC Camera Zoom'])
        self.assertEqual(g.pc_camera_zoom_names([g.FAR_CAMERA_ZOOM], {'pc_camera_zoom': '1'}), ['PC Camera Zoom'])
        self.assertEqual(g.pc_camera_zoom_names([g.FAR_CAMERA_ZOOM], {}), [])
        self.assertEqual(g.pc_camera_zoom_names([], {'far_camera_zoom': '1'}, {g.FAR_CAMERA_ZOOM}), ['Far Camera Zoom'])


class WindowSizeTest(unittest.TestCase):
    def test_the_game_knows_the_launcher_sizes(self):
        """gpu/shim/sanctuary_graphics.h ResolutionSizes, which sizes the window, matches SIZES."""
        header = (paths.ROOT / 'gpu' / 'shim' / 'sanctuary_graphics.h').read_text(encoding='utf-8')
        found = {name: (int(w), int(h)) for name, w, h in re.findall(r'\{"(\w+)", \{(\d+), (\d+)\}\}', header)}
        self.assertEqual(found, g.SIZES)



class AspectRatioTest(unittest.TestCase):
    """The launcher's Aspect ratio filter: the render resolutions of one aspect ratio."""

    def test_aspect_of_a_resolution(self):
        self.assertEqual([g.aspect_of(r) for r in ('native', '720p', '1360x768', '1280x800', '3440x1440',
                                                   '5120x1440', '1280x960', '5120x2160')],
                         ['16:9', '16:9', '16:9', '16:10', '21:9', '32:9', '4:3', '21:9'])
        self.assertEqual(g.aspect_of('1280x1024'), '5:4')  # a mod's size outside the named ones

    def test_aspects_in_a_fixed_order_with_the_others_last(self):
        self.assertEqual(g.aspects(g.RESOLUTIONS), ['16:9', '16:10', '21:9', '32:9', '4:3'])
        self.assertEqual(g.aspects(g.resolutions(('1280x1024',))), ['16:9', '16:10', '21:9', '32:9', '4:3', '5:4'])

    def test_resolutions_of_an_aspect_smallest_first_native_on_top(self):
        self.assertEqual(g.resolutions_for('16:9', g.RESOLUTIONS),
                         ['native', '480p', '720p', '1360x768', '900p', '1440p', '1800p', '4K'])
        self.assertEqual(g.resolutions_for('16:10', g.RESOLUTIONS), ['1280x800', '1440x900', '1920x1200', '2560x1600'])
        self.assertEqual(g.resolutions_for('4:3', g.RESOLUTIONS),
                         ['1280x960', '1440x1080', '1920x1440', '2048x1536', '2560x1920'])

    def test_switching_aspect_keeps_the_closest_size(self):
        self.assertEqual(g.closest_resolution('16:10', '1440p', g.RESOLUTIONS), '2560x1600')
        self.assertEqual(g.closest_resolution('4:3', 'native', g.RESOLUTIONS), '1440x1080')
        self.assertEqual(g.closest_resolution('16:9', '1280x800', g.RESOLUTIONS), '1360x768')
        self.assertEqual(g.closest_resolution('16:10', '1440x900', g.RESOLUTIONS), '1440x900')  # already of it

    def test_labels_without_the_aspect_ratio_for_the_filtered_list(self):
        self.assertEqual(g.resolution_label('1800p', aspect=False), '1800p · 3200 × 1800')
        self.assertEqual(g.resolution_label('3440x1440', aspect=False), '3440 × 1440 (beta)')
        self.assertEqual(g.resolution_label('1800p'), '1800p · 3200 × 1800 · 16:9')  # elsewhere it stays

if __name__ == '__main__':
    unittest.main()
