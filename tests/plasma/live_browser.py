"""Exercise the visible Debian Firefox on disposable CI runners. No local web server."""
import json
from pathlib import Path
import socket
import time
from urllib.parse import urlsplit


class Browser:
    """Small client for Firefox's built-in Marionette WebDriver transport."""
    def __init__(self, port, pause):
        self.pause = pause
        self.sequence = 0
        self.buffer = bytearray()
        until = time.monotonic() + 70
        host = '127.0.0.1'
        while True:
            try:
                self.sock = socket.create_connection((host, port), 2)
                self.sock.settimeout(0.2)
                hello = self.packet(8)
                if hello.get('marionetteProtocol') == 3:
                    break
                raise ConnectionError('Unexpected Marionette handshake')
            except OSError:
                if hasattr(self, 'sock'):
                    self.sock.close()
                if time.monotonic() > until:
                    raise
                host = '::1' if host == '127.0.0.1' else '127.0.0.1'
                self.buffer.clear()
                pause(0.5)
        self.call('NewSession', pageLoadStrategy='eager')
        self.call('SetTimeouts', pageLoad=25000, implicit=1000)

    def packet(self, timeout=40):
        until = time.monotonic() + timeout
        while time.monotonic() < until:
            if b':' in self.buffer:
                start = self.buffer.index(b':')
                size = int(self.buffer[:start])
                end = start + 1 + size
                if len(self.buffer) >= end:
                    data = json.loads(self.buffer[start + 1:end])
                    del self.buffer[:end]
                    return data
            try:
                data = self.sock.recv(65536)
                if not data:
                    raise ConnectionError('Firefox closed the connection')
                self.buffer.extend(data)
            except socket.timeout:
                self.pause(0.05)
        raise TimeoutError('No response from Firefox')

    def call(self, command, **params):
        self.sequence += 1
        data = json.dumps([0, self.sequence, 'WebDriver:' + command, params]).encode()
        self.sock.sendall(str(len(data)).encode() + b':' + data)
        kind, seq, error, result = self.packet()
        assert kind == 1 and seq == self.sequence
        if error:
            raise RuntimeError(error['error'] + ' ' + error['message'][:160])
        return result.get('value', result) if result else None

    def find(self, selector):
        return self.call('FindElement', using='css selector', value=selector)['element-6066-11e4-a52e-4f735466cecf']

    def text(self, selector):
        return self.call('GetElementText', id=self.find(selector))

    def verify(self, domain, selector, expected):
        until = time.monotonic() + 15
        last = ''
        while time.monotonic() < until:
            self.pause(0.5)
            try:
                url = self.call('GetCurrentURL')
                parts = urlsplit(url)
                text = self.text(selector)
                last = (parts.hostname, text[:110])
                if (parts.scheme == 'https' and parts.hostname and (parts.hostname == domain or
                        parts.hostname.endswith('.' + domain)) and expected.casefold() in text.casefold()):
                    self.pause(1)
                    print('FIREFOX_PAGE', parts.hostname, parts.path[:80],
                          self.call('GetTitle')[:110], text[:110].replace('\n', ' '), flush=True)
                    return
            except RuntimeError as err:
                last = str(err)
        raise AssertionError((expected, last))


def exercise(port, pause, capture, type_text):
    browser = Browser(port, pause)
    try:
        for label, url, domain, phrase in [
            ('debian', 'https://www.debian.org/', 'debian.org', 'Debian'),
            ('plasma', 'https://kde.org/plasma-desktop/', 'kde.org', 'Plasma'),
        ]:
            browser.call('Navigate', url=url)
            browser.verify(domain, 'body', phrase)
            capture('site-' + label)

        # Exercise the same UTF-8 message used by the Android input connection.
        # Inspect the real field before submission, without a synthetic web page.
        browser.call('Navigate', url='https://docs.python.org/3/search.html')
        entry = browser.find('input[name=q]')
        browser.call('ElementClick', id=entry)
        pause(1)
        for chunk in ('Linux ', 'П', 'Test1', 'Test2', 'X'):
            type_text(chunk)
            pause(1)
            print('FOCUS_VALUE', repr(browser.call('GetElementProperty', id=entry, name='value')), flush=True)
        for i in range(10):
            value = browser.call('GetElementProperty', id=entry, name='value')
            if value == 'Linux Привет 13':
                break
            pause(.4)
        capture('typing')
        print('PLASMA_TYPED_VALUE', repr(value), flush=True)
        assert value == 'Linux Привет 13', 'Keyboard input lost text or case'
        print('PLASMA_UTF8_INPUT_PASS', flush=True)

        # Type into the actual search boxes, submit with Return and require
        # a match in the results, not just the echoed query or page title.
        successes = []
        for label, url, field, query, domain, result, match in [
            ('web', 'https://duckduckgo.com/', 'input[type=search], input[name=q], input[placeholder], textarea',
             'Debian 13 Trixie', 'duckduckgo.com', 'article h2 a, .result__title a', 'Debian'),
            ('yahoo', 'https://search.yahoo.com/', 'input[name=p]', 'KDE Plasma desktop',
             'yahoo.com', '#web h3 a, #web a h3', 'KDE'),
            ('wiki', 'https://www.wikipedia.org/', '#searchInput', 'KDE Plasma',
             'wikipedia.org', '#mw-content-text', 'KDE Plasma'),
            ('man', 'https://manpages.debian.org/', 'input[name=q]', 'apt-get',
             'manpages.debian.org', 'body', 'APT package handling utility'),
            ('pathlib', 'https://docs.python.org/3/search.html', 'input[name=q]', 'pathlib',
             'docs.python.org', '#search-results li a', 'pathlib'),
            ('sqlite', 'https://docs.python.org/3/search.html', 'input[name=q]', 'sqlite3',
             'docs.python.org', '#search-results li a', 'sqlite3'),
        ]:
            try:
                browser.call('Navigate', url=url)
                pause(2)
                entry = browser.find(field)
                browser.call('ElementClear', id=entry)
                browser.call('ElementSendKeys', id=entry, text=query)
                pause(0.5)
                browser.call('ElementSendKeys', id=entry, text='\ue007')
                browser.verify(domain, result, match)
                if label == 'wiki':
                    assert 'Plasma' in browser.text('#firstHeading')
                pause(1)
                capture('search-' + label)
                if label == 'pathlib':
                    link = browser.find('#search-results li a[href*="library/pathlib.html"]')
                    browser.call('ElementClick', id=link)
                    browser.verify(domain, 'h1', 'pathlib')
                    capture('article-' + label)
                    print('FIREFOX_DOC_LINK_PASS', flush=True)
                successes.append((domain, query))
                print('FIREFOX_QUERY_PASS', domain, query, flush=True)
            except (RuntimeError, AssertionError) as err:
                print('FIREFOX_QUERY_UNCONFIRMED', label, err, flush=True)
                capture('unconfirmed-' + label)
            if label == 'pathlib' and len(successes) >= 3:
                break
        assert len(successes) >= 3 and len(set(site for site, _ in successes)) >= 2, successes
        capture('firefox')
        print('PLASMA_LIVE_BROWSER_PASS', successes, flush=True)
    finally:
        browser.sock.close()
