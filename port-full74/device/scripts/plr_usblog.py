"""Log-only consumer of ljhhkx529/QcomXnuUsbDebug. No control-plane or diagnostic commands."""
from plr_build import *
import tarfile

def build_log(a):
    rev='de6d7548cf85f7c4f10eee3d6936790eb30bf97d'
    archive=project/'work/full74/evidence/community-log/qcom-usb.tgz'
    assert sha(archive)=='244cd899dc6270c5dc868b24a6cd6244aba0ad8f27008184be840ca46a95a844'
    usb=a.out/'QcomXnuUsbDebug'
    # Read only the required upstream files. Never patch the pinned checkout.
    with tarfile.open(archive,'r:gz') as pkg:
        for name in ('usb/Dwc3.c','usb/Dwc3.h','usb/Dwc3Regs.h','usb/LICENSE.m1n1',
                     'include/QcomUsbSoc.h','include/QcomXnuUsbDebug.h','include/QcomUsbScreenshot.h',
                     'kernel/QcomXnuUsbDebug.c','kernel/QcomUsbBuffer.h','soc/QcomUsbQualify.h',
                     'soc/QcomUsbQualify.c','soc/QcomUsbDmaDomain.c','soc/QcomUsbDmaDomain.h'):
            p=usb/name
            p.parent.mkdir(exist_ok=True,parents=True)
            p.write_bytes(pkg.extractfile('QcomXnuUsbDebug-'+rev+'/'+name).read())
    (a.out/'Dwc3.LICENSE.m1n1').write_bytes((usb/'usb/LICENSE.m1n1').read_bytes())
    args=['-DQUD_SOC_HEADER="PlrUsbSoc.h"']+['-I'+str(usb/i) for i in ('include','kernel','soc')]
    core=usb/'usb/Dwc3.c'
    core.write_bytes(sp.check_output(['patch','-s','-o','-','-i',str(kit/'PlrDwc3.patch'),str(core)]))
    a.compile(core,args)
    a.compile(usb/'soc/QcomUsbDmaDomain.c',args)
    inspect=a.out/'PlrUsbInspect.c'
    inspect.write_text((usb/'soc/QcomUsbQualify.c').read_text().split('QUSB_RESULT QcomUsbQualifyIdentityDma',1)[0])
    a.compile(inspect,args)
    # Line ranges refer to the immutable MIT backend above. Keep the original
    # typed callbacks and MMIO restrictions. Exclude command handlers, SMCs,
    # early 5s wait, diagnostic injection and the host reboot hook.
    backend=usb/'kernel/QcomXnuUsbDebug.c'
    assert sha(backend)=='87545dfefe832a436bb6045cc1047c022e770c52c2c190949e792dedc92e265e'
    lines=backend.read_text().splitlines(True)
    def part(start,end):
        return ''.join(lines[start-1:end])
    source=(part(1,6)+part(11,16)+part(26,40)+part(47,50)+part(59,71)+part(77,77)
            +part(104,108)+part(115,122)+part(171,220)+'    if (free_bytes)\n'+part(224,225)
            +part(248,398)+part(401,458)+'    (void)cache_sync(cpu,bytes,direction,usb_dma,sizeof(usb_dma));\n'
            +part(464,624))
    source=source.replace('ml_static_vtop(', 'ml_vtophys(').replace('if ((base &','if (!base || (base &')
    # Keep native __DATA below the first retained AppleARMPlatform allocation.
    source=source.replace('usb_log_bytes[SOC_USB_LOG_BUFFER_BYTES]','usb_log_bytes[16u * 1024u]')
    # Keep the pinned character formatting helpers. PlrUsbLog.c owns both
    # drain and notice placement, including when the CPU FIFO stays busy.
    for old in ('soc_usb_buffer_write(', 'soc_usb_buffer_drain('):
        assert source.count(old)==1 and old not in part(625,857)
    source=source.replace('soc_usb_buffer_write(', 'plr_backlog_append(')
    for first,after in [('static size_t backlog_sink(', 'static char *append_text('),
                        ('/* Small in-band accounting records', 'static void fail(')]:
        assert source.count(first)==source.count(after)==1
        source=source[:source.index(first)]+source[source.index(after):]
    assert 'soc_usb_buffer_drain(' not in source and 'loss_notice_owned(' not in source
    # Keep the real marker strings intact for the final image audit. Otherwise
    # clang lowers the small copies to immediate stores and split literals.
    source=source.replace('static char *append_text(', 'static __attribute__((noinline)) char *append_text(')
    # Unlike the early boot path, late io_map may sleep. All mappings and
    # translations run on the pinned worker with interrupts enabled.
    init=(part(625,635).replace('int qcom_usb_debug_init(', 'static int plr_init_owned(')
          .replace('flags, frequency','frequency').replace('enabled = 0, ret = 0','ret = 0')
          +part(669,675)+part(680,682)+part(695,820)+part(849,851)+part(856,857))
    init=''.join(line for line in init.splitlines(True) if 'diag_checkpoint(' not in line)
    init=init.replace(
        'native.status.qcom_result = (uint32_t)result;', 'snapshot = inherited;\n    native.status.qcom_result = (uint32_t)result;')
    source+='static QUSB_INHERITED snapshot;\n'
    init=init.replace('if (!halt_inherited())', 'if (!phy_core_halted())')
    init=init.replace('QCOM XNU USB CDC ACM v1','PLR XNU USB CDC ACM v1')
    assert 'diag_' not in init and 'phy_core_halted()' in init and 'acquire(&flags)' not in init
    (a.out/'PlrUsbBackend.inc').write_text(source+init)
    a.compile(kit/'PlrUsbLog.c',args)
