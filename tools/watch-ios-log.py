#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Follow or replay PLR110 xnu.log. Default view reassembles FXUI messages.

Reads only local capture files. --raw writes the original bytes, including
control characters. Redirect raw output to a file for untrusted captures.
"""
import argparse
import codecs
from collections import Counter, namedtuple
import os
from pathlib import Path
import re
import sys
import time

FULL = Path(__file__).resolve().parents[1] / 'work/full74'
sys.path.insert(0, str(FULL))
import plrui
sys.path.pop(0)

OUT = FULL / 'out'
BOOT = re.compile(r'[0-9a-fA-F]{16}')
FX = re.compile(r'^FXLOG[ \t]+(?:\d+\.\d+|\[redacted\]\.000)[ \t]+([^\s\[]{1,255})\[(-?\d{1,10})\] ?(.*)$')
OPEN = re.compile(rb'FXLOG (?:stream open|local stream open(?: sources=[1-9][0-9]{0,2}| all=1 labels=[0-9]{1,3} '
                  rb'flags=[0-9a-f]{1,8} log=[01] trace=[01] objc=[01] monitor=[01])?)')
ALERT = re.compile(r'panic|fault|sigbus|sigabrt|sigtrap|crash|fail|timeout|error|dropped', re.I)
USER_METRICS = tuple(b'PLR ui'+suffix+b' ' for suffix in (b'clock',b'stream',b'flow',b'stat',b'event',b'mon',b'reopen'))
CHUNK = 65536
MAX_MESSAGE = 8 * 1024 * 1024
# event.text is a single physical line for kernel and FXLOG records, or the
# exact decoded message for FXUI. Only kind='kernel' may supply kernel markers.
Event = namedtuple('Event', 'kind proc text fields', defaults=(None,))


def capture(root, boot):
    if boot:
        return root / boot / 'xnu.log'
    try:
        with (root/'pending').open('rb') as src:
            pending = src.read(64).strip().decode('ascii')
        if BOOT.fullmatch(pending):
            return root / pending / 'xnu.log'
    except (OSError, UnicodeError):
        pass
    latest = None
    for path in root.glob('*/xnu.log'):
        if not BOOT.fullmatch(path.parent.name):
            continue
        try:
            candidate = (path.stat().st_mtime_ns, path)
        except FileNotFoundError:
            continue
        if latest is None or candidate > latest:
            latest = candidate
    return latest[1] if latest else None


def tail_start(stream, size, lines):
    """Seek backwards in blocks. Tail counts physical lines, including an unfinished one."""
    if lines is None or not size:
        return 0
    if not lines:
        return size
    pos = size
    need = lines
    while pos:
        start = max(0, pos-CHUNK)
        stream.seek(start)
        block = stream.read(pos-start)
        if pos == size and block.endswith(b'\n'):
            need += 1
        found = block.count(b'\n')
        if found >= need:
            end = len(block)
            for _ in range(need):
                end = block.rfind(b'\n', 0, end)
            return start+end+1
        need -= found
        pos = start
    return 0


def chunks(root, boot, lines, once, interval=0.25):
    """Yield raw chunks and a None boundary whenever a follow target changes."""
    identity, offset = None, 0
    while True:
        path = capture(root, boot)
        try:
            if path is None:
                raise FileNotFoundError('no boot logs in '+str(root))
            with path.open('rb') as stream:
                st = os.fstat(stream.fileno())
                new = path, st.st_dev, st.st_ino
                if identity != new or st.st_size < offset:
                    if identity is not None:
                        yield None
                    offset = tail_start(stream, st.st_size, lines) if identity is None else 0
                    identity = new
                    if not once:
                        print(f'→ {path}', file=sys.stderr, flush=True)
                stream.seek(offset)
                # A producer may keep extending the file. Recheck the identity
                # after each snapshot so that switching pending still works.
                while offset < st.st_size:
                    chunk = stream.read(min(CHUNK, st.st_size-offset))
                    if not chunk:
                        break
                    offset += len(chunk)
                    yield chunk
                if once:
                    return
        except FileNotFoundError:
            if once:
                raise
        time.sleep(interval)


def file_chunks(src):
    """Accept file handles for multi-GiB captures, plus strings for historical fixtures."""
    if isinstance(src, (str,bytes)):
        for offset in range(0,len(src),CHUNK):
            part=src[offset:offset+CHUNK]
            yield part.encode('utf8','surrogateescape') if isinstance(part,str) else part
    else:
        while part := src.read(CHUNK):
            yield part


def physical(blocks, require_newline=False):
    """Yield lines without CRLF and mark *all* pieces of an oversize line."""
    carry = b''
    split = False
    for block in blocks:
        if block is None:
            # Do not splice an unfinished old line onto a new capture.
            if carry.startswith((b'FXUI ',b'FXLOG ')):
                yield carry.rstrip(b'\r'), True
            carry, split = b'', False
            yield None, False
            continue
        parts = (carry+block).split(b'\n')
        carry = parts.pop()
        for line in parts:
            yield line.rstrip(b'\r'), split or len(line)>CHUNK
            split = False
        if len(carry)>CHUNK:
            yield carry, True
            carry, split = b'', True
    if carry:
        yield carry.rstrip(b'\r'), split or require_newline or carry.startswith(b'FXUI ')


def visible(value):
    """One display row per event, with terminal controls rendered as escapes."""
    if value.isprintable():
        return value
    def escape(c):
        if c.isprintable() or c=='\t':
            return c
        if 0xdc80 <= ord(c) <= 0xdcff:
            return f'\\x{ord(c)-0xdc00:02x}'
        return c.encode('unicode_escape').decode('ascii')
    return ''.join(map(escape,value))


class Decoder:
    """Keep wire framing separate from both application text and kernel evidence."""
    def __init__(self, *, stream=False):
        self.messages = plrui.Messages(spill=stream)
        self.issues = Counter()
        self.pending_proc = ''
        self.limit = None if stream else MAX_MESSAGE

    def incomplete(self, why):
        m=self.messages
        if m.parts is not None:
            self.issues['incomplete']+=1
            body=m.file if m.file is not None else plrui.text(m.bytes)
            m.file=None
            event=Event('fragment',m.long_name or self.pending_proc,body,
                        f'incomplete {why} parts={m.frags}')
            m.drop()
            yield event

    def feed(self, raw, damaged=False):
        m=self.messages
        if raw is None:
            yield from self.incomplete('rotation')
            m.restart()
            return
        if damaged:
            self.issues['physical_fragments']+=1
            yield from self.incomplete('physical fragment')
            yield Event('fragment','',plrui.text(raw),'physical fragment')
            return
        if raw.startswith(b'FXUI '):
            frame=plrui.wire.ui_frame(raw)
            if not frame:
                yield from self.incomplete('bad frame')
                self.issues['malformed']+=1
                yield Event('fragment','',plrui.text(raw),'malformed FXUI')
                return
            src=plrui.NAMES[frame[1]-1]
            if frame[5]==0:
                yield from self.incomplete('new message')
                self.pending_proc=src
            elif (m.parts is None or m.frags!=frame[5] or
                  m.parts!=(frame[0],frame[1],frame[2],frame[3],frame[4],frame[7],*frame[9:])):
                yield from self.incomplete('fragment gap')
                self.issues['orphan']+=1
                yield Event('fragment',src,plrui.text(raw),'orphan FXUI')
                return
            if self.limit is not None and len(m.bytes)>self.limit-len(frame[8]):
                yield from self.incomplete('message limit')
                self.issues['oversize']+=1
                yield Event('fragment',src,plrui.text(raw),'oversize FXUI')
                return
            msg=m.feed(raw)
            if msg is not None:
                yield Event('fxui',msg['source'],msg['text'],msg)
            elif m.parts is None:
                self.issues['invalid']+=1
                yield Event('fragment',src,plrui.text(raw),'missing FXUI literal' if raw.startswith(b'FXUI v3 ') else 'invalid FXUI')
            return
        if raw.startswith(b'FXLOG '):
            if OPEN.fullmatch(raw):
                yield from self.incomplete('stream restart')
                m.restart()
            line=plrui.text(raw)
            match=FX.fullmatch(line)
            yield Event('fxlog',match[1] if match else '',line,match)
            return
        if raw.startswith(USER_METRICS):
            yield Event('metric','fuxi-logdump',plrui.text(raw))
            return
        if b'FXUI ' in raw or b'FXLOG ' in raw:
            self.issues['mixed']+=1
            yield from self.incomplete('interleaved wire data')
            yield Event('fragment','',plrui.text(raw),'interleaved wire data')
            return
        yield Event('kernel','',plrui.text(raw))

    def events(self, rows):
        for raw, damaged in rows:
            yield from self.feed(raw, damaged)
        yield from self.incomplete('end of input')


def display(event):
    body=visible(event.text)
    if event.kind=='fragment':
        return f'[unassembled {event.fields}] {body}'
    if event.kind!='fxui':
        return body
    msg=event.fields
    state=' [truncated]' if msg['truncated'] else ''
    if not msg['formatted']:
        state+=' [formatter unavailable]'
    timing=(f" mt={msg['mach_ticks']} tid={msg['thread_id']} type={msg['event_type']:x} lv={msg['level']:x}"
            if 'mach_ticks' in msg else '')
    name=visible(event.proc) or '<unknown>'
    return (f"FXUI us={msg['callback_us']} {name}[{msg['pid']}] n={msg['sequence']} "
            f"{msg['kind']}{timing}{state} {body}")


def stream_display(event,color):
    """Render a private spill file without turning it into an unbounded string."""
    prefix=display(event._replace(text=''))
    if color: prefix=('\033[33m' if event.kind=='fragment' else '\033[36m')+prefix
    sys.stdout.write(prefix)
    event.text.seek(0)
    decoder=codecs.getincrementaldecoder('utf-8')('surrogateescape')
    while True:
        piece=event.text.read(CHUNK)
        sys.stdout.write(visible(decoder.decode(piece,final=not piece)))
        if not piece: break
    print('\033[0m' if color else '',flush=True)


class Compact:
    """Display only. Emit the first occurrence, summarize identical repeats.
    Keep stream order and all original bytes available via --full and --raw.
    """
    def __init__(self):
        self.rows={}
        self.since=0
        self.n=0

    def flush(self):
        for key,(first,last,extra) in self.rows.items():
            if extra:
                name,pid,tid=key[:3]
                print(f'FXUI repeats +{extra} {visible(name)}[{pid}] tid={tid} n={first}..{last} (see --full)',flush=True)
        self.rows.clear()
        self.n=0

    def keep(self,event):
        if event.kind!='fxui':
            if event.kind=='fragment' or event.text.startswith('FXLOG local stream '):
                self.flush()
            return True
        f=event.fields
        us=f['callback_us']
        if self.n>=2048 or not 0<=us-self.since<1000000 or len(self.rows)>=256:
            self.flush()
        if not self.n: self.since=us
        self.n+=1
        if (len(event.text)>768 or len(event.proc)>255 or not f['formatted'] or f['truncated'] or
                f['kind'] in ('loss','fault')): return True
        key=(event.proc,f['pid'],f.get('thread_id'),f.get('event_type'),f.get('level'),f['kind'],event.text)
        first,_,extra=self.rows.get(key,(f['sequence'],0,-1))
        self.rows[key]=(first,f['sequence'],extra+1)
        return extra<0


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out',type=Path,default=OUT,help='capture directory containing pending')
    parser.add_argument('--boot',help='pin a 16-digit BOOT ID instead of following pending')
    parser.add_argument('--once',action='store_true',help='replay and exit')
    parser.add_argument('-n','--lines',type=int,help='initial physical tail (default 80, all with --once)')
    parser.add_argument('--proc',action='append',default=[],help='user process, comma-separated or repeated')
    parser.add_argument('--grep',help='case-insensitive regex on decoded message or display row')
    group=parser.add_mutually_exclusive_group()
    group.add_argument('--user',action='store_true',help='FXUI, FXLOG, logger metrics and damaged wire records')
    group.add_argument('--kernel',action='store_true',help='other console records only')
    group.add_argument('--raw',action='store_true',help='original bytes, no filtering, reassembly or ANSI color')
    parser.add_argument('--color',choices=('always','never','auto'),default='auto')
    fmt=parser.add_mutually_exclusive_group()
    fmt.add_argument('--compact',action='store_true',help='summarize repeats in display only (default on live TTY)')
    fmt.add_argument('--full',action='store_true',help='one row per decoded message')
    args=parser.parse_args()
    compact=Compact() if args.compact or (not args.full and sys.stdout.isatty() and not args.once) else None
    if args.boot and not BOOT.fullmatch(args.boot):
        parser.error('invalid boot ID')
    if args.kernel and args.proc:
        parser.error('--proc selects userspace logs')
    if args.raw and (args.proc or args.grep):
        parser.error('--raw preserves all bytes and cannot filter messages')
    if args.lines is not None and args.lines<0:
        parser.error('--lines must be nonnegative')
    if args.lines is None and not args.once and not args.raw:
        args.lines=80
    procs={p.strip().casefold() for value in args.proc for p in value.split(',') if p.strip()}
    try:
        pattern=re.compile(args.grep,re.I) if args.grep else None
    except re.error as error:
        parser.error(str(error))
    color=args.color=='always' or (args.color=='auto' and sys.stdout.isatty() and 'NO_COLOR' not in os.environ)
    try:
        blocks=chunks(args.out,args.boot,args.lines,args.once)
        if args.raw:
            for block in blocks:
                if block:
                    sys.stdout.buffer.write(block)
                    sys.stdout.buffer.flush()
            return
        # The explicit regular-expression view needs a bounded string. Raw
        # bytes and the default full event view have no message length cutoff.
        for event in Decoder(stream=pattern is None).events(physical(blocks)):
            user=event.kind!='kernel'
            selected=(not args.user or user) and (not args.kernel or not user) and (
                not procs or event.proc.casefold() in procs)
            if not isinstance(event.text,str):
                with event.text:
                    if selected: stream_display(event,color)
                continue
            if not selected:
                continue
            line=display(event)
            if pattern and not (pattern.search(event.text) or pattern.search(line)):
                continue
            if compact and not compact.keep(event): continue
            if color:
                code=33 if event.kind=='fragment' else 31 if ALERT.search(line) else 36 if user else 37
                line=f'\033[{code}m{line}\033[0m'
            print(line,flush=True)
        if compact: compact.flush()
    except BrokenPipeError:
        with open(os.devnull,'w') as sink:
            os.dup2(sink.fileno(),sys.stdout.fileno())
    except OSError as exc:
        parser.exit(1,f'{exc}\n')
    except KeyboardInterrupt:
        if compact: compact.flush()


if __name__=='__main__':
    main()
