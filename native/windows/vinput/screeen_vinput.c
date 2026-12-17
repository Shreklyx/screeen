/* Screeen Virtual Input – a KMDF driver that presents clearly identified virtual HID devices (Microsoft's Virtual
 * HID Framework, VHF), fed by the Screeen app while a paired, authorized device controls this computer.
 *
 * What it does, and what it does not:
 *  - Root-enumerated device "Screeen Virtual Input"; its virtual keyboard+mouse and controllers appear under it in
 *    Device Manager, with vendor/product id 0. No real hardware identity is borrowed, nothing is hidden.
 *  - A device is plugged in only while it is used (IOCTL_SCREEEN_VINPUT_PLUG) and unplugged when the app says so or
 *    its handle goes away (the app ended or crashed): first neutral reports – nothing stays pressed – then removed.
 *  - Only one handle at a time (exclusive device). The interface is open to SYSTEM and administrators, and for
 *    read/write to the interactive user (the INF's Security) – but the keyboard and mouse (slot 0) only to a handle
 *    opened by an administrator or the system: a normal program must not be able to type into UAC's prompt or the
 *    secure desktop through us. Game controllers can't do that, so the signed-in user's app may use them.
 *  - It never reads the computer's own devices and has no network side: the app decides who may control.
 */
#include <ntifs.h>
#include <wdf.h>
#include <vhf.h>
#include <initguid.h>

#include "vinput_shared.h"

DEFINE_GUID(GUID_SCREEEN_VINPUT_INTERFACE, 0x3b571098, 0x2b63, 0x4352, 0x84, 0x85, 0xa1, 0xcb, 0x3c, 0x64, 0xc7, 0xcc);

#define SV_TAG 'IVSS'

typedef struct _SV_DEVICE {
  WDFWAITLOCK lock;
  VHFHANDLE vhf[SCREEEN_VINPUT_SLOTS];
  ULONG plugged; /* bit n: vhf[n] is there */
} SV_DEVICE;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(SV_DEVICE, SvDevice)

typedef struct _SV_FILE {
  BOOLEAN keyboard; /* opened by an administrator or the system: slot 0 allowed */
} SV_FILE;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(SV_FILE, SvFile)

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD SvDeviceAdd;
EVT_WDF_DEVICE_SELF_MANAGED_IO_CLEANUP SvSelfManagedIoCleanup;
EVT_WDF_DEVICE_FILE_CREATE SvFileCreate;
EVT_WDF_FILE_CLEANUP SvFileCleanup;
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL SvIoDeviceControl;

static NTSTATUS SvSubmit(VHFHANDLE vhf, const UCHAR* report, ULONG length) {
  /* VHF keeps its own copy (no EvtVhfReadyForNextReadReport registered: VHF buffers the reports) */
  UCHAR copy[SCREEEN_VINPUT_MAX_REPORT];
  HID_XFER_PACKET packet;
  if (length < 1 || length > sizeof(copy)) return STATUS_INVALID_PARAMETER;
  RtlCopyMemory(copy, report, length);
  packet.reportBuffer = copy;
  packet.reportBufferLen = length;
  packet.reportId = copy[0];
  return VhfReadReportSubmit(vhf, &packet);
}

/* everything released on that slot's device */
static VOID SvNeutral(SV_DEVICE* d, ULONG slot) {
  UCHAR r[SCREEEN_VINPUT_MAX_REPORT];
  if (!(d->plugged & (1u << slot))) return;
  if (slot == SCREEEN_VINPUT_SLOT_KBM) {
    RtlZeroMemory(r, sizeof(r));
    r[0] = SCREEEN_VINPUT_ID_KEYBOARD;
    (VOID) SvSubmit(d->vhf[slot], r, SCREEEN_VINPUT_KEYBOARD_LEN);
    screeen_vinput_mouse_report(r, 0, 0, 0, 0, 0);
    (VOID) SvSubmit(d->vhf[slot], r, SCREEEN_VINPUT_MOUSE_LEN);
  } else {
    screeen_vinput_pad_report(r, 0, 0, 0, 0, 0, 0, 0);
    (VOID) SvSubmit(d->vhf[slot], r, SCREEEN_VINPUT_PAD_LEN);
  }
}

/* (passive level, the lock held) */
static VOID SvUnplug(SV_DEVICE* d, ULONG slot) {
  if (!(d->plugged & (1u << slot))) return;
  SvNeutral(d, slot);
  VhfDelete(d->vhf[slot], TRUE); /* waits until VHF has let go of it */
  d->vhf[slot] = WDF_NO_HANDLE;
  d->plugged &= ~(1u << slot);
}

static VOID SvUnplugAll(SV_DEVICE* d) {
  ULONG slot;
  for (slot = 0; slot < SCREEEN_VINPUT_SLOTS; ++slot) SvUnplug(d, slot);
}

/* (passive level, the lock held) */
static NTSTATUS SvPlug(WDFDEVICE device, SV_DEVICE* d, ULONG slot) {
  VHF_CONFIG config;
  VHFHANDLE vhf = WDF_NO_HANDLE;
  NTSTATUS status;
  if (d->plugged & (1u << slot)) return STATUS_SUCCESS;
  if (slot == SCREEEN_VINPUT_SLOT_KBM)
    VHF_CONFIG_INIT(&config, WdfDeviceWdmGetDeviceObject(device), (USHORT)sizeof(screeen_vinput_kbm_descriptor),
                    (PUCHAR)screeen_vinput_kbm_descriptor);
  else
    VHF_CONFIG_INIT(&config, WdfDeviceWdmGetDeviceObject(device), (USHORT)sizeof(screeen_vinput_pad_descriptor),
                    (PUCHAR)screeen_vinput_pad_descriptor);
  config.VendorID = SCREEEN_VINPUT_VENDOR_ID; /* no manufacturer's ids borrowed */
  config.ProductID = SCREEEN_VINPUT_PRODUCT_ID;
  config.VersionNumber = SCREEEN_VINPUT_DEVICE_VERSION;
  status = VhfCreate(&config, &vhf);
  if (!NT_SUCCESS(status)) return status;
  status = VhfStart(vhf);
  if (!NT_SUCCESS(status)) {
    VhfDelete(vhf, TRUE);
    return status;
  }
  d->vhf[slot] = vhf;
  d->plugged |= 1u << slot;
  return STATUS_SUCCESS;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registryPath) {
  WDF_DRIVER_CONFIG config;
  WDF_DRIVER_CONFIG_INIT(&config, SvDeviceAdd);
  config.DriverPoolTag = SV_TAG;
  return WdfDriverCreate(driver, registryPath, WDF_NO_OBJECT_ATTRIBUTES, &config, WDF_NO_HANDLE);
}

NTSTATUS SvDeviceAdd(WDFDRIVER driver, PWDFDEVICE_INIT init) {
  WDF_PNPPOWER_EVENT_CALLBACKS pnp;
  WDF_FILEOBJECT_CONFIG fileConfig;
  WDF_OBJECT_ATTRIBUTES attributes;
  WDF_IO_QUEUE_CONFIG queueConfig;
  WDFDEVICE device;
  SV_DEVICE* d;
  NTSTATUS status;
  ULONG slot;
  UNREFERENCED_PARAMETER(driver);
  PAGED_CODE();

  WdfDeviceInitSetExclusive(init, TRUE); /* one handle at a time: one app feeds the devices */
  WdfDeviceInitSetCharacteristics(init, FILE_DEVICE_SECURE_OPEN, TRUE);

  WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
  pnp.EvtDeviceSelfManagedIoCleanup = SvSelfManagedIoCleanup;
  WdfDeviceInitSetPnpPowerEventCallbacks(init, &pnp);

  WDF_FILEOBJECT_CONFIG_INIT(&fileConfig, SvFileCreate, WDF_NO_EVENT_CALLBACK, SvFileCleanup);
  WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, SV_FILE);
  attributes.ExecutionLevel = WdfExecutionLevelPassive;
  WdfDeviceInitSetFileObjectConfig(init, &fileConfig, &attributes);

  WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, SV_DEVICE);
  status = WdfDeviceCreate(&init, &attributes, &device);
  if (!NT_SUCCESS(status)) return status;
  d = SvDevice(device);
  for (slot = 0; slot < SCREEEN_VINPUT_SLOTS; ++slot) d->vhf[slot] = WDF_NO_HANDLE;
  d->plugged = 0;
  status = WdfWaitLockCreate(WDF_NO_OBJECT_ATTRIBUTES, &d->lock);
  if (!NT_SUCCESS(status)) return status;

  WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queueConfig, WdfIoQueueDispatchSequential);
  queueConfig.EvtIoDeviceControl = SvIoDeviceControl;
  WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
  attributes.ExecutionLevel = WdfExecutionLevelPassive; /* VhfCreate/VhfDelete need passive level */
  status = WdfIoQueueCreate(device, &queueConfig, &attributes, WDF_NO_HANDLE);
  if (!NT_SUCCESS(status)) return status;

  return WdfDeviceCreateDeviceInterface(device, &GUID_SCREEEN_VINPUT_INTERFACE, NULL);
}

VOID SvSelfManagedIoCleanup(WDFDEVICE device) {
  SV_DEVICE* d = SvDevice(device);
  PAGED_CODE();
  WdfWaitLockAcquire(d->lock, NULL);
  SvUnplugAll(d);
  WdfWaitLockRelease(d->lock);
}

VOID SvFileCreate(WDFDEVICE device, WDFREQUEST request, WDFFILEOBJECT file) {
  SV_FILE* f = SvFile(file);
  PIRP irp = WdfRequestWdmGetIrp(request);
  PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
  UNREFERENCED_PARAMETER(device);
  PAGED_CODE();
  f->keyboard = FALSE;
  /* who opened it: the create's own security context (the caller's token, impersonation included) */
  if (stack->Parameters.Create.SecurityContext && stack->Parameters.Create.SecurityContext->AccessState) {
    PSECURITY_SUBJECT_CONTEXT subject = &stack->Parameters.Create.SecurityContext->AccessState->SubjectSecurityContext;
    SeLockSubjectContext(subject);
    f->keyboard = SeTokenIsAdmin(SeQuerySubjectContextToken(subject));
    SeUnlockSubjectContext(subject);
  }
  WdfRequestComplete(request, STATUS_SUCCESS);
}

VOID SvFileCleanup(WDFFILEOBJECT file) {
  /* the app closed it, ended or crashed: release everything and unplug (the device is exclusive: all ours) */
  SV_DEVICE* d = SvDevice(WdfFileObjectGetDevice(file));
  PAGED_CODE();
  WdfWaitLockAcquire(d->lock, NULL);
  SvUnplugAll(d);
  WdfWaitLockRelease(d->lock);
}

static ULONG SvReportLength(ULONG slot, UCHAR id) {
  if (slot == SCREEEN_VINPUT_SLOT_KBM) {
    if (id == SCREEEN_VINPUT_ID_KEYBOARD) return SCREEEN_VINPUT_KEYBOARD_LEN;
    if (id == SCREEEN_VINPUT_ID_MOUSE) return SCREEEN_VINPUT_MOUSE_LEN;
    return 0;
  }
  return id == SCREEEN_VINPUT_ID_PAD ? SCREEEN_VINPUT_PAD_LEN : 0;
}

VOID SvIoDeviceControl(WDFQUEUE queue, WDFREQUEST request, size_t outputLength, size_t inputLength, ULONG code) {
  WDFDEVICE device = WdfIoQueueGetDevice(queue);
  SV_DEVICE* d = SvDevice(device);
  SV_FILE* f = SvFile(WdfRequestGetFileObject(request));
  NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
  ULONG_PTR information = 0;
  UNREFERENCED_PARAMETER(outputLength);
  UNREFERENCED_PARAMETER(inputLength);

  if (code == IOCTL_SCREEEN_VINPUT_INFO) {
    struct screeen_vinput_info* info = NULL;
    status = WdfRequestRetrieveOutputBuffer(request, sizeof(*info), (PVOID*)&info, NULL);
    if (NT_SUCCESS(status)) {
      WdfWaitLockAcquire(d->lock, NULL);
      info->version = SCREEEN_VINPUT_VERSION;
      info->plugged = d->plugged;
      info->keyboard = f->keyboard ? 1u : 0u;
      WdfWaitLockRelease(d->lock);
      information = sizeof(*info);
    }
  } else if (code == IOCTL_SCREEEN_VINPUT_PLUG || code == IOCTL_SCREEEN_VINPUT_UNPLUG ||
             code == IOCTL_SCREEEN_VINPUT_REPORT) {
    UCHAR* in = NULL;
    size_t length = 0;
    status = WdfRequestRetrieveInputBuffer(request, 1, (PVOID*)&in, &length);
    if (NT_SUCCESS(status)) {
      const ULONG slot = in[0];
      if (slot >= SCREEEN_VINPUT_SLOTS) {
        status = STATUS_INVALID_PARAMETER;
      } else if (slot == SCREEEN_VINPUT_SLOT_KBM && !f->keyboard) {
        status = STATUS_ACCESS_DENIED; /* keyboard and mouse: administrators and the system only */
      } else {
        WdfWaitLockAcquire(d->lock, NULL);
        if (code == IOCTL_SCREEEN_VINPUT_PLUG) {
          status = length == 1 ? SvPlug(device, d, slot) : STATUS_INVALID_PARAMETER;
        } else if (code == IOCTL_SCREEEN_VINPUT_UNPLUG) {
          if (length == 1) SvUnplug(d, slot);
          status = length == 1 ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
        } else if (!(d->plugged & (1u << slot))) {
          status = STATUS_DEVICE_NOT_CONNECTED;
        } else if (length < 2 || length - 1 != SvReportLength(slot, in[1])) {
          status = STATUS_INVALID_PARAMETER; /* a report of its id's exact length, nothing else */
        } else {
          status = SvSubmit(d->vhf[slot], in + 1, (ULONG)(length - 1));
        }
        WdfWaitLockRelease(d->lock);
      }
    }
  }
  WdfRequestCompleteWithInformation(request, status, information);
}
