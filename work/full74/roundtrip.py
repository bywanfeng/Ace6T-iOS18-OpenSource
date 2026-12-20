"""One ephemeral PLR110 test using platform-tools. Based on mu-pass/roundtrip.py."""
from selected import (qualify,connected,Handset,NONCE,OUT,IMAGE,SHA,REFERENCE,TARGET,
                      read,write_new,call,now,sha,dt,json,sp,re)
import struct,serve,bootlog,portlog
import time,sys

def diagnostic_text(value,serial,local):
    """Keep multiline output and undecodable bytes in matched local diagnostics."""
    if isinstance(value,bytes):
        value=value.decode('utf8','surrogateescape' if local else 'replace')
    if local: return value
    if serial: value=value.replace(serial,'[redacted]')
    return value[:400]

def run(submit=False,previous=None):
    if not submit:
        qualify()
        serve.prepare()
        return
    if (OUT/'submitted.json').exists():raise RuntimeError('already submitted')
    import bootresult,xnuusb
    local=xnuusb.local_ui_profile(OUT)
    log=OUT/('roundtrip-'+dt.datetime.now().strftime('%Y%m%d-%H%M%S-%f')+'.json')
    state=dict(image=SHA,requested_nonce=NONCE,events=[],log=log.name,phase='qualify',
               partition_writes_requested=False,usb_backend='LIBUSB',mode='boot-and-serve')
    def note(k,v):
        bootlog.note(OUT,k,v)
        state['events'].append([now(),k,v])
        tmp=log.with_suffix('.tmp')
        tmp.write_text(json.dumps(state,indent=2)+'\n')
        tmp.replace(log)
        print(k,v,flush=True)
        if k in ('phase','failure','temporary_boot','receiver','stage','volume_receiver','xnu_capture'):
            try:return bootresult.publish(OUT,state)
            except (OSError,ValueError,KeyError,IndexError,TypeError) as err:
                # The secondary index must not interrupt a primary trace.
                print('boot-result write failed',err,file=sys.stderr,flush=True)
    def phase(name):
        state['phase']=name
        note('phase',name)
    serial=None
    def clean(value):
        return diagnostic_text(value,serial,local)
    try:
        phase('qualify')
        state['kernel']=qualify()['kernel']
        phase('media-prepare')
        rows=serve.prepare()
        phase('device-identity')
        if previous:
            if not re.fullmatch('[0-9a-f]{16}',previous) or previous==NONCE:
                raise ValueError('invalid previous boot id')
            sub=read(OUT.parent/previous/'submitted.json')
            rc,devices=call('fastboot','devices')
            assert not rc and len(devices.splitlines())==1
            serial,mode=devices.split()
            assert mode=='fastboot' and sha((previous+serial).encode())==sub['device_identity']
        else:
            serial=connected()
        phone=Handset(serial)
        state['device_identity']=phone.identity()
        note('request','PLR110 D74AP 22G100 temporary boot and USB media only')
        if not previous:
            phase('adb-reboot-bootloader')
            phone.adb('reboot','bootloader')
        phase('fastboot-boot')
        write_new(OUT/'submitted.json',dict(state,when=now()))
        rc,v=call('fastboot','-s',serial,'boot',str(IMAGE),timeout=100,preserve_output=local)
        note('temporary_boot',dict(rc=rc,response=clean(v)))
        if rc:
            note('failure',dict(phase=state['phase'],rc=rc,response=clean(v)))
            raise SystemExit(2)
        import usbprocess
        phase('firmware-usb')
        try:
            usbprocess.transfer(rows,note)
        except Exception as exc:
            if not any(k=='volume_receiver' for _,k,_ in state['events']):raise
            # A verified END precedes host teardown. Still collect the independent CDC.
            note('post_receipt_error',dict(type=type(exc).__name__,message=clean(str(exc))))
        if not any(k=='volume_receiver' for _,k,_ in state['events']):
            note('failure',dict(phase=state['phase'],message='missing verified PLR18END'))
            raise SystemExit(4)
        phase('xnu-cdc')
        def capture(record):
            # Live refreshes belong to xnu-usb.json. Avoid repeatedly expanding the event log.
            prior=state['events'][-1]
            if (prior[1]=='xnu_capture' and prior[2]['state']==record['state']=='receiving'
                and prior[2].get('panic_offset')==record.get('panic_offset')):
                try:bootresult.publish(OUT,dict(state,events=state['events']+[[now(),'xnu_capture',record]]))
                except (OSError,ValueError,KeyError,IndexError,TypeError):pass
                return
            note('xnu_capture',record)
        stats=xnuusb.collect(OUT,notify=capture)
        # Exit status describes what was captured. A desktop requires independent observation.
        if 'panic_offset' in stats:raise SystemExit(7)
        if stats['state']=='collector-error':raise SystemExit(6)
        if not stats['bytes']:raise SystemExit(5)
    except Exception as exc:
        error=dict(phase=state['phase'],type=type(exc).__name__)
        if isinstance(exc,sp.TimeoutExpired):
            error.update(timeout=exc.timeout,output=clean(exc.stdout or b''),stderr=clean(exc.stderr or b''))
        else:
            error['message']=clean(str(exc))
            if isinstance(exc,AssertionError):
                at=exc.__traceback__
                while at.tb_next:at=at.tb_next
                error['line']=at.tb_lineno
                error['file']=at.tb_frame.f_code.co_filename.split('/')[-1]
        if state['phase']=='firmware-usb':note('usb_error',error)
        note('failure',error)
        # A subprocess traceback can include an unredacted handset serial.
        raise RuntimeError(json.dumps(error,ensure_ascii=False)) from None

# Legacy diagnostics for older archived rounds, never invoked by run().
def reset_log(phone,state,folder):
    """Keep the next stock boot distinct from the Mu boot that preceded it."""
    assert phone.boot()==state['boot_after'] and phone.identity()==state['device_identity']
    def shell(cmd):
        return phone.adb('shell',cmd)
    lines=shell(r"""cat /proc/bootloader_log | strings | grep -iE '(^|[ -])(usb:|usb_|qusb_|boot_usb_|dwc3|SMMU|IOMMU|wdog|watchdog|APPS_WDOG|NOC error|RST:|PM: (Reset|PON))' | grep -ivE 'serial|cmdline|usb_eud|serialno|(^|[^a-z])sn[=:]' || :""").splitlines()
    data=dict(boot_id=state['requested_nonce'],boot_after=state['boot_after'],read_at=now(),
        source='Following ColorOS boot; these are not the Mu event logs.',
        boot_reason=phone.prop('ro.boot.bootreason'),
        last_boot_reason=shell('cat /proc/last_boot_reason 2>/dev/null || :'),
        pstore_files=shell('ls -1 /sys/fs/pstore/ 2>/dev/null || :').splitlines(),
        pmic_on=shell('cat /sys/pmic_info/pon_reason 2>/dev/null || :').splitlines(),
        pmic_off=shell('cat /sys/pmic_info/poff_reason 2>/dev/null || :').splitlines(),
        early_log_present=shell('test -e /sys/firmware/devicetree/base/chosen/unixnu,plr110-full74-log && echo yes || echo no')=='yes',
        stock_log=lines)
    assert phone.boot()==state['boot_after']
    write_new(folder/'stock-recovery.json',data)

def recovery(phone,state,note):
    assert state['requested_nonce']==NONCE and phone.identity()==state['device_identity']
    boot=state['boot_before']
    current=phone.system()
    note('after',current)
    assert current==TARGET
    state['boot_after']=phone.boot()
    note('boot_changed',state['boot_after']!=boot)
    state['after_hashes']=phone.hashes()
    same={k:state['after_hashes'][k]==h for k,h in state['before_hashes'].items()}
    note('hashes_unchanged',same)
    assert all(same.values()) and state['boot_after']!=boot
    note('android_confirmed',True)
    if not phone.absent():
        raw=phone.raw()
        (OUT/'sec.bin').write_bytes(raw)
        assert len(raw)==34*8
        marker=struct.unpack('>34Q',raw)
        assert marker[:2]==(0x504c524350553035,int(NONCE,16))
        note('early_failure',dict(stage=marker[2],status=hex(marker[3]),details=list(map(hex,marker[9:]))))
        from selected import MARKER
        path=MARKER+'-log'
        if phone.adb('shell','test -f '+path+' && echo present || echo absent')=='present':
            import os
            from selected import SDK
            raw=sp.check_output([SDK/'adb','-s',phone.serial,'exec-out','cat',path],env={**os.environ,'ADB_LIBUSB':'1'},timeout=8)
            data=early_payload(raw,int(NONCE,16))
            (OUT/'early.log').write_bytes(data)
            serial=bootlog.Serial(OUT)
            serial.record(data,'EARLY')
            serial.flush('EARLY')
            note('early_recovered_bytes',len(data))
    note('boot_reason',phone.prop('ro.boot.bootreason'))
    assert phone.boot()==state['boot_after']
    try:
        reset_log(phone,state,OUT)
    except (OSError,RuntimeError,AssertionError,sp.SubprocessError) as e:
        note('reset_log_unavailable',type(e).__name__)

def early_payload(raw,nonce):
    if not 24<len(raw)<=32768+24:raise ValueError('early log size')
    magic,n,length=struct.unpack_from('>8sQQ',raw)
    if (magic,n,length)!=(b'PLR18RAM',nonce,len(raw)-24):raise ValueError('early log identity')
    return raw[24:]

if __name__=='__main__':
    if len(sys.argv)==3 and sys.argv[1]=='--from-fastboot':run(True,sys.argv[2])
    elif sys.argv[1:] in (['--preflight'],['--once']):run(sys.argv[1:]==['--once'])
    else:raise SystemExit('--preflight, --once or --from-fastboot PREVIOUS_BOOT_ID')
