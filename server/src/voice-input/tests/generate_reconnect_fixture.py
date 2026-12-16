"""C++ body extractor used by server/tests/generate_voice_service_fixture.py.

Copied from the reference's windows/tests/generate_reconnect_fixture.py (only extract_body; the
TSF reconnect generator itself has no macOS counterpart). The voice fixture generator imports
`extract_body` from this module.
"""

import re


TOKENS = re.compile(
    r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|[{}]',
    re.DOTALL,
)


def extract_body(source, marker):
    start = source.index(marker) + len(marker)
    opening = None
    depth = 0
    for token in TOKENS.finditer(source, start):
        if token.group() == '{':
            if opening is None:
                opening = token.start()
            depth += 1
        elif token.group() == '}':
            depth -= 1
            if opening is not None and depth == 0:
                return source[opening:token.end()]
    raise ValueError(f'Unclosed production handler: {marker}')
