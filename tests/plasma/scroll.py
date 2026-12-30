"""Generate repeatable terminal updates in the disposable Plasma guest."""
from pathlib import Path
import time

stop = Path('/tmp/finish')
Path('/tmp/animated').touch()
counter = 0
while not stop.exists():
    print(str(counter) + "  scrolling test  " * 5, flush=True)
    counter += 1
    time.sleep(.033)
print("BACKGROUND WORK FINISHED", counter, flush=True)
Path('/tmp/finished').write_text(str(counter))
