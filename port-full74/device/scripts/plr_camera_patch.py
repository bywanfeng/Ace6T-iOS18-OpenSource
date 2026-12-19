# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build a PLR110 copy of Nuwa's 22G100 ABI. Only operate on pinned source in memory."""
from pathlib import Path

def format_table(devices):
    blocks = []
    for side in ('Back', 'Front'):
        formats = devices[side + ' Camera']['MultiStream']['FigCaptureStreamFormats']
        rows = []
        for spec in formats.values():
            fields = [
                spec['SensorWidth'], spec['SensorHeight'],
                spec.get('FESWidth', 0) if spec.get('FES') else 0,
                spec.get('FESHeight', 0) if spec.get('FES') else 0,
                spec.get('MaxFrameRate', 30), spec.get('Binned', False),
                spec.get('SIFREnabled', False), spec.get('SIFRBinningFactor', int(bool(spec.get('SIFREnabled')))),
                spec.get('AutoFocusSystem', 2), spec.get('SensorCropWidth', 0),
                spec.get('SensorCropHeight', 0)]
            assert all(isinstance(x, int) and 0 <= x < 65536 for x in fields)
            rows.append('    { ' + ', '.join(str(int(x)) for x in fields) + ' },')
        assert len(rows) == (12 if side == 'Back' else 14)
        blocks.append('static const NuwaStreamFormatSpec kNuwa' + side +
                      'Formats[] = {\n' + '\n'.join(rows) + '\n};\n')
    return '\n'.join(blocks) + '\n'


def patch_hal(camera: Path, devices: dict) -> str:
    source = (camera / 'NuwaIspCapture.m').read_text()
    pixels = (camera / 'NuwaCameraFill.h').read_text()

    def cut(start, end, insert=''):
        nonlocal source
        left = source.index(start)
        right = source.index(end, left + len(start))
        source = source[:left] + insert + source[right:]

    def replace(before, after, count=1):
        nonlocal source
        if source.count(before) != count:
            raise ValueError('Unexpected 22G100 HAL source for ' + before)
        source = source.replace(before, after)

    # Only the pixel format enum is needed. Exclude Nuwa frame synthesis, frame
    # metadata, dispatch timers, Objective-C swizzling and global exception hooks.
    cut('// Native iOS', '#import <Foundation', '// PLR110 D74 device and stream enumeration.\n')
    replace('#include "NuwaCameraFill.h"', pixels[pixels.index('enum {'):pixels.index('};') + 2])
    cut('/* Exact block signatures', 'enum {')
    cut(' * FigCaptureStream implementation', 'typedef struct {\n    NuwaBaseObjectRef selfRef',
        ' * PLR110 22G100 stream ABI */\n#include "PlrCameraTorch.h"\n')
    cut('    uint64_t framesSent;', '    CFTypeRef portType;')
    cut('    void *queue;', '} NuwaStreamStorage;')
    replace('} NuwaStreamFormatSpec;', '    int32_t cropW, cropH;\n} NuwaStreamFormatSpec;')
    cut('/* Exact D64 (', 'static NSDictionary *nuwa_make_format_entry', format_table(devices))
    replace('    if (spec->sifr && spec->sifrBin > 0)', '''    if (spec->cropW > 0 && spec->cropH > 0) {
        entry[@"SensorCropWidth"] = @(spec->cropW);
        entry[@"SensorCropHeight"] = @(spec->cropH);
    }
    if (spec->sifr && spec->sifrBin > 0)''')
    cut('/* Must return a mutable dictionary', 'static NSDictionary *nuwa_color_info_for_params')
    cut('static CVPixelBufferRef nuwa_create_filled_pixel_buffer', 'static void nuwa_stream_invalidate')
    replace('    nuwa_stream_stop_timer_locked(st);\n', '', 2)
    cut('    if (st->queue) {', '\n}\n\nstatic CFStringRef nuwa_stream_copy_debug')
    cut('    bool triggerStill = false;', '    os_unfair_lock_lock(&st->lock);')
    cut('        triggerStill = true;', '    } else if ([k isEqualToString:@"MultipleOutputSupportEnabled"])',
        '        os_unfair_lock_unlock(&st->lock);\n        return kNuwaErrNotSupported;\n')
    cut('    if (triggerStill && st->queue)', 'static OSStatus nuwa_stream_v3_noop', '''    return noErr;
}

static OSStatus nuwa_stream_start(NuwaBaseObjectRef obj) {
    if (!obj) return kNuwaErrParam;
    nuwa_cam_log("sensor stream unavailable: no PLR110 CSI/ISP backend");
    return kNuwaErrNotSupported;
}
static OSStatus nuwa_stream_stop(NuwaBaseObjectRef obj) {
    return obj ? noErr : kNuwaErrParam;
}
static OSStatus nuwa_stream_add_attachments(NuwaBaseObjectRef obj, CMSampleBufferRef sb, CFDictionaryRef options) {
    (void)obj; (void)sb; (void)options;
    return kNuwaErrNotSupported;
}

''')
    cut('    /* Exact D64AP', '    st->moduleInfo =')
    cut('        @"ModuleSerialNumberString":', '        @"SensorWidth":')
    cut('    dispatch_queue_t q = dispatch_queue_create(', '    *outStream = stream;')
    cut(' * Path B1 runtime hooks', ' * Public entry point called by CMCapture')
    replace('    nuwa_install_path_b1_hooks();\n', '')
    replace('    bool running;\n', '')
    replace('@"CompressedStillImageCaptureSupported": @YES', '@"CompressedStillImageCaptureSupported": @NO')
    replace('@"FirmwareLoaded"]) {\n        val = CFRetain(kCFBooleanTrue);',
            '@"FirmwareLoaded"]) {\n        val = CFRetain(kCFBooleanFalse);')
    # Both the FigCaptureDevice and its rear stream may receive torch properties.
    replace('        @"SupportedPropertiesDictionary": nuwa_prop_desc', '''        @"TorchLevel": nuwa_prop_desc(@"Number", @"ReadWrite"),
        @"TorchAvailable": nuwa_prop_desc(@"Boolean", @"ReadOnly"),
        @"SupportedPropertiesDictionary": nuwa_prop_desc''', 2)
    for scope, rear in [('stream', '!st->isFront'), ('device', 'true')]:
        for method, handler in [('copy', 'plr_copy_torch(rear, k, valueOut)'), ('set', 'plr_set_torch(rear, k, value)')]:
            pos = source.index('static OSStatus nuwa_' + scope + '_' + method + '_property(')
            pos = source.index('    if ([k isEqualToString:', pos)
            source = source[:pos] + '''    if (plr_torch_key(k)) {
        const bool rear = ''' + rear + ''';
        os_unfair_lock_unlock(&st->lock);
        return ''' + handler + ''';
    }
''' + source[pos:]
    replace('0x0514', '0x0714', 3)
    replace('0x0703', '0x0803', 3)
    for before, after in [('Front-WHITE', 'Front'), ('Back-BLUE', 'Back'),
                          ('(Front=WHITE, Back=BLUE)', '(D74 enumeration only)'),
                          ('Nuwa Camera', 'PLR110 Camera'), ('NuwaISP', 'PlrISP'),
                          ('NuwaCaptureStream', 'PlrCaptureStream'), ('@"Nuwa"', '@"PLR110"'),
                          ('org.unixnu.nuwa.camera', 'org.unixnu.plr.camera'),
                          ('[nuwa-camera-hal]', '[plr-camera-hal]')]:
        source = source.replace(before, after)
    for invalid in ('nuwa_camera_fill', 'nuwa_deliver_frame', 'nuwa_make_frame_metadata',
                    'method_setImplementation', 'nuwa_install_', 'dispatch_source_create',
                    'CMSampleBufferCreate', 'Front-WHITE', 'Back-BLUE', 'D64'):
        assert invalid not in source, invalid
    return source
