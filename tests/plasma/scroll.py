"""Generate repeatable terminal updates in the disposable Plasma guest."""
from pathlib import Path
import os
import time

stop = Path('/tmp/finish')
Path('/tmp/animated').touch()
counter = 0
save = Path('/tmp/soak-start').exists()
while not stop.exists():
    print(str(counter) + "  scrolling test  " * 5, flush=True)
    if save and counter % 15 == 0:
        with Path('/root/scroll-checkpoints').open('a') as log:
            print(counter // 15, file=log, flush=True)
            os.fsync(log.fileno())
    counter += 1
    time.sleep(.033)
print("BACKGROUND WORK FINISHED", counter, flush=True)
Path('/tmp/finished').write_text(str(counter))
