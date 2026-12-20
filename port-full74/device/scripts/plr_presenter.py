#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Adapt the private presenter and preserve the A829 buffer state on retry."""
import hashlib

EXPECTED = {
    'Ace6tA829PageTable.h': '68c3982fceb1a8f9ec857e085c487e00ca140b033d8498b352c71793af76e393',
    'Ace6tA829Buffers.h': '62ad0f973efd3330875a8fb1bc17dd6e1a73867ed05906f30032d3b7359572cc',
    'PlrA829.cpp': '7fb627c3ed062e1b34692022da18ad2ebe33bdb452d0e2bb4cbfa6aea67142c0',
}


def replace(s, a, b, count=1):
    if s.count(a) != count:
        raise ValueError('unexpected staging source at ' + a.splitlines()[0])
    return s.replace(a, b)


FOLD = '''
    // All PFNs, attributes and levels are validated before leaf publication.
    // Fold only adjoining PTE words on the same L3 page, within this operation.
    // Never retain a mapping, physical address, table pointer or dirty range.
    struct LeafClean {
        const Ops &ops;
        uint64_t *table = nullptr;
        size_t first = 0, end = 0;
        void flush() {
            if (table) ops.cleanRange(ops.cookie, &table[first], (end - first) * sizeof(uint64_t));
            table = nullptr;
        }
        void append(uint64_t *leaf, size_t start, size_t pages) {
            if (table != leaf || end != start) {
                flush();
                table = leaf;
                first = start;
            }
            end = start + pages;
        }
    };
'''


def adapt(name, s):
    if hashlib.sha256(s.encode()).hexdigest() != EXPECTED[name]:
        raise ValueError('unexpected SHA for ' + name)
    if name == 'Ace6tA829PageTable.h':
        marker = '    Ops ops_{};'
        s = replace(s, marker, FOLD + marker)
        s = replace(s, 'bool useOverride = false) {',
                    'bool useOverride = false, bool presenter = false) {')
        s = replace(s, 'uint64_t baseIova = 0) {', 'uint64_t baseIova = 0, bool presenter = false) {')
        for side in ('added', 'removed'):
            marker = f'        size_t {side}Leaves = 0;'
            s = replace(s, marker, marker+'\n        LeafClean clean{ops_};')
            marker = '        ops_.barrier(ops_.cookie);\n        ' + (
                'leafPages_ += addedLeaves;' if side=='added' else 'if (leafPages_ >= removedLeaves)')
            s = replace(s,marker,'        clean.flush();\n'+marker)
        for n in (20,16):
            indent=' '*n
            marker=indent+'ops_.cleanRange(ops_.cookie, &leaf[l3], size_t(pages) * sizeof(uint64_t));'
            s=replace(s, marker, indent+'if (presenter) clean.append(leaf,l3,size_t(pages));\n'+
                      indent+'else '+marker.lstrip())
        return s
    if name == 'Ace6tA829Buffers.h':
        s=replace(s, '        bool pendingMap;',
                  '        bool pendingMap;\n        bool presenterRead; // private 2D source only')
        s=replace(s, 'private:\n    static constexpr size_t kHandleBuckets',
                  '''    static_assert(sizeof(Buffer) == 160 && __builtin_offsetof(Buffer, leases) == 64,
                  "use the existing padding byte only");
private:
    static bool presenter(const Buffer *b) {
        return b->presenterRead && b->imported && b->permissions == ArmSmmu4KRead;
    }
    static constexpr size_t kHandleBuckets''')
        s=replace(s,'0, imported, false, false, 0, 0, {}','0, imported, false, false, false, 0, 0, {}')
        s=replace(s,'b->address, b->permissions, true);','b->address, b->permissions, true, presenter(b));',2)
        s=replace(s,'unmapRanges(b->segments, b->segmentCount, b->address);',
                  'unmapRanges(b->segments, b->segmentCount, b->address, presenter(b));')
        s=replace(s,'            b->permissions = 0;',
                  '            b->permissions = 0;\n            b->presenterRead = false;')
        # A fresh arena is disposable until the last map succeeds. Do not
        # unlink any pending BO or set its residency while the build can fail.
        first='                b->inTable = true;'
        s=replace(s,first,'''            }
            for (Buffer *b = head; b; b = b->next) {
                if (!b->address) continue;
'''+first)
        # Existing arenas are updated in place. A later allocation failure
        # must not swallow an earlier unmap or a successfully inserted BO.
        # Keep the flag through failed calls, even if the caller then removes
        # the failing BO. Consume it only when handing a table to the caller.
        s=replace(s, '        bool changed = hadUnmaps;\n        hadUnmaps = false;\n', '')
        s=replace(s, '            changed = true;', '            hadUnmaps = true;')
        s=replace(s, '        *changedOut = changed;',
                  '        *changedOut = hadUnmaps;\n        hadUnmaps = false;')
        s=replace(s, 'hadUnmaps', 'tablesDirty', 7)
        # Client gate or exclusive scanout lease is held across this call and
        # the submit. Only walk pinned descriptors. Do not take an arena ref,
        # publish leaves, unlink pending BOs, or consume tablesDirty here.
        marker='    // Incrementally synchronize only newly mapped BOs'
        s=replace(s, marker, '''    IOReturn preparePendingSegments() {
        for (Buffer *b = pendingHead; b; b = b->pendingNext) {
            const IOReturn status = cacheSegments(b);
            if (status) return status;
        }
        return kIOReturnSuccess;
    }
''' + marker)
        return s
    return replace(s,'            if(!buffers.map(handle,source,ArmSmmu4KRead))return true;',
                   '''            auto *bo=buffers.find(handle);
            if(bo && !buffers.map(handle,source,ArmSmmu4KRead)){
                bo->presenterRead=true;
                return true;
            }''')
