# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0

"""Generate and check the native C reference from the public headers."""

import os
from pathlib import Path
import subprocess
from xml.etree import ElementTree

from sphinx.errors import ExtensionError
from sphinx.util import logging

DOCS = Path(__file__).resolve().parent
COMPONENTS = ('esp_vision_libs', 'esp_vision_runtime')
LOGGER = logging.getLogger(__name__)


def validate_functions(xml_dir):
    """Require documentation for every function extracted from the public headers."""
    names = set()
    index = ElementTree.parse(xml_dir / 'index.xml')
    for header in index.findall("./compound[@kind='file']"):
        root = ElementTree.parse(xml_dir / (header.get('refid') + '.xml'))
        for function in root.findall("./compounddef[@kind='file']/sectiondef/memberdef[@kind='function']"):
            name = function.findtext('name')
            location = function.find('location')
            names.add(name)
            params = [node.text for node in function.findall('./param/declname')]
            param_docs = function.findall(".//parameterlist[@kind='param']/parameteritem")
            documented = [node.text for item in param_docs for node in item.findall('./parameternamelist/parametername')]
            missing = []
            if not function.findtext('briefdescription/para'):
                missing.append('brief description')
            if params != documented or any(
                not item.findtext('parameterdescription/para')
                or any(node.get('direction') not in {'in', 'out', 'inout'}
                       for node in item.findall('./parameternamelist/parametername'))
                for item in param_docs
            ):
                missing.append('parameter descriptions or directions')
            if (
                function.findtext('type') != 'void'
                and function.find(".//simplesect[@kind='return']/para") is None
                and function.find(".//parameterlist[@kind='retval']/parameteritem/parameterdescription/para") is None
            ):
                missing.append('return value description')
            if missing:
                raise ExtensionError(f"{location.get('file')}:{location.get('line')}: {name}: missing or mismatched "
                                     + ', '.join(missing))
    if not names:
        raise ExtensionError(f'No public functions extracted in {xml_dir}')
    return len(names)


def configure(app, config):
    """Build XML separately for each Breathe project."""
    projects = {}
    for component in COMPONENTS:
        output = Path(app.doctreedir).resolve() / 'native-api' / component
        output.mkdir(parents=True, exist_ok=True)
        subprocess.run(
            ['doxygen', str(DOCS / 'Doxyfile.native')],
            cwd=DOCS.parent / 'components' / component,
            env={**os.environ, 'ESP_VISION_NATIVE_DOC_OUTPUT': str(output)},
            check=True,
        )
        xml_dir = output / 'xml'
        count = validate_functions(xml_dir)
        LOGGER.info('%s: validated %d public function descriptions', component, count)
        projects[component] = str(xml_dir)
    config.breathe_projects = projects
