"""List advertised entry points of the local test build, not a conformance claim."""
import ctypes as c
from pathlib import Path
import re
import sys

header = Path(sys.argv[1]).read_text()
core = header.split('#define VK_VERSION_1_0 1', 1)[1].split('#define VK_VERSION_1_1 1', 1)[0]
commands = set(re.findall(r'VKAPI_CALL\s+(vk\w+)\(', core))
lookup = c.CDLL(sys.argv[2]).vk_icdGetInstanceProcAddr
lookup.argtypes = [c.c_void_p, c.c_char_p]
lookup.restype = c.c_void_p
# Pocket's lookup_proc currently ignores the instance. This test is specific
# to that library and does not apply to a system Vulkan loader.
missing = sorted(name for name in commands if not lookup(None, name.encode()))
print(f'Pocket ICD: {len(commands) - len(missing)}/{len(commands)} Vulkan 1.0 entry points')
print('Unavailable:', ', '.join(missing))
