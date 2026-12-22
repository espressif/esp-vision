# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Exercise the Libs release gates without contacting the registry."""

from hashlib import sha256
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

import yaml

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools/ci'))
import verify_vision_libs_candidate as candidate


class LibsPublicationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        path = ROOT / '.github/workflows/upload_component.yml'
        cls.workflow = yaml.load(path.read_text(), Loader=yaml.BaseLoader)
        cls.job = cls.workflow['jobs']['upload']
        cls.actions = [step for step in cls.job['steps']
                       if step.get('uses', '').startswith('espressif/upload-components-ci-action@')]

    def test_gitlab_only_verifies_the_installed_candidate(self):
        config = (ROOT / '.gitlab/ci/native-libs.yml').read_text()
        ci = yaml.safe_load(config)
        self.assertNotIn('publish_vision_libs', ci)
        self.assertNotIn('IDF_COMPONENT_API_TOKEN', config)
        self.assertNotIn('component upload', config)
        self.assertIn('verify_vision_libs_candidate.py', ' '.join(ci['native_libs_components']['script']))

    def test_only_libs_on_upstream_master_can_publish(self):
        events = self.workflow['on']
        self.assertEqual(set(events), {'pull_request', 'push'})
        self.assertEqual(events['push'], {'branches': ['master'], 'paths': ['components/esp_vision_libs/**']})
        self.assertIn('components/esp_vision_libs/**', events['pull_request']['paths'])
        self.assertEqual(self.workflow['permissions'], {'contents': 'read'})
        self.assertEqual(self.job['if'], "github.repository == 'espressif/esp-vision'")
        self.assertEqual(len(self.actions), 2)
        check, publish = self.actions
        self.assertEqual(check['uses'], publish['uses'])
        manifest = yaml.safe_load((ROOT / 'components/esp_vision_libs/idf_component.yml').read_text())
        component = {'namespace': 'espressif', 'components': 'components/esp_vision_libs',
                     'repository_url': manifest['repository']}
        self.assertEqual(check['if'], "github.event_name == 'pull_request'")
        self.assertEqual(check['with'], {**component, 'dry_run': 'true'})
        self.assertEqual(publish['if'], "github.event_name == 'push' && github.ref == 'refs/heads/master'")
        self.assertEqual(publish['with'], {**component, 'api_token': '${{ secrets.IDF_COMPONENT_API_TOKEN }}'})
        self.assertEqual(str(self.workflow).count('secrets.IDF_COMPONENT_API_TOKEN'), 1)

    def test_zxing_is_available_before_packaging(self):
        steps = self.job['steps']
        commands = [step.get('run', '') for step in steps[:steps.index(self.actions[0])]]
        self.assertTrue(any('git submodule update --init' in cmd and
                            'components/esp_vision_libs/src/backends/zxing/third_party/zxing-cpp' in cmd
                            for cmd in commands))

    def test_wrong_commit_or_replaced_artifact_is_rejected(self):
        with tempfile.TemporaryDirectory() as folder:
            package = Path(folder)
            version = yaml.safe_load((ROOT / 'components/esp_vision_libs/idf_component.yml').read_text())['version']
            archive = package / 'mirror/archives' / f'esp_vision_libs_{version}.tgz'
            archive.parent.mkdir(parents=True)
            archive.write_bytes(b'candidate')
            record = {'archive': archive.name, 'archive_sha256': sha256(archive.read_bytes()).hexdigest(),
                      'version': version}
            receipt = {'target': 'esp32p4', 'profile': 'libs', 'source_sha': 'a' * 40,
                       'installed': {'esp_vision_libs': record}}
            (package / 'candidate-installation.json').write_text(json.dumps(receipt))
            with self.assertRaisesRegex(ValueError, 'receipt'):
                candidate.verified_archive(package, 'b' * 40)
            with patch.object(candidate, 'check_archive', return_value={'version': version}) as validate:
                self.assertEqual(candidate.verified_archive(package, 'a' * 40), archive)
                validate.assert_called_once_with(archive, expected_commit='a' * 40)
            archive.write_bytes(b'replaced')
            with self.assertRaisesRegex(ValueError, 'differs'):
                candidate.verified_archive(package, 'a' * 40)
