// macOS: re-enumerate ONE ESP32-S3 USB-Serial-JTAG device, selected by its
// USB serial number (the MAC, e.g. 24:58:7C:5C:20:40). Recovers a wedged host
// CDC driver without touching the board or any other USB device.
//   clang -o usb_reenumerate tools/usb_reenumerate.c \
//         -framework IOKit -framework CoreFoundation
//   ./usb_reenumerate 24:58:7C:5C:20:40
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOCFPlugIn.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/usb/IOUSBLib.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char** argv) {
  if (argc != 2) {
    fprintf(stderr, "usage: %s <usb serial number>\n", argv[0]);
    return 2;
  }
  int vid = 0x303a, pid = 0x1001;  // Espressif USB-Serial-JTAG
  CFMutableDictionaryRef match = IOServiceMatching(kIOUSBDeviceClassName);
  CFNumberRef v = CFNumberCreate(NULL, kCFNumberIntType, &vid);
  CFNumberRef p = CFNumberCreate(NULL, kCFNumberIntType, &pid);
  CFDictionarySetValue(match, CFSTR(kUSBVendorID), v);
  CFDictionarySetValue(match, CFSTR(kUSBProductID), p);
  io_iterator_t it;
  if (IOServiceGetMatchingServices(kIOMainPortDefault, match, &it) !=
      KERN_SUCCESS) {
    return 1;
  }
  int done = 0;
  io_service_t dev;
  while ((dev = IOIteratorNext(it))) {
    char serial[64] = {0};
    CFStringRef sn = IORegistryEntryCreateCFProperty(
        dev, CFSTR(kUSBSerialNumberString), NULL, 0);
    if (sn) CFStringGetCString(sn, serial, sizeof serial, kCFStringEncodingUTF8);
    if (strcmp(serial, argv[1]) != 0) {
      IOObjectRelease(dev);
      continue;
    }
    IOCFPlugInInterface** plug = NULL;
    SInt32 score;
    if (IOCreatePlugInInterfaceForService(dev, kIOUSBDeviceUserClientTypeID,
                                          kIOCFPlugInInterfaceID, &plug,
                                          &score) != KERN_SUCCESS ||
        !plug) {
      continue;
    }
    IOUSBDeviceInterface320** di = NULL;
    (*plug)->QueryInterface(plug,
                            CFUUIDGetUUIDBytes(kIOUSBDeviceInterfaceID320),
                            (LPVOID*)&di);
    (*plug)->Release(plug);
    if (di && (*di)->USBDeviceOpenSeize(di) == KERN_SUCCESS) {
      done = (*di)->USBDeviceReEnumerate(di, 0) == KERN_SUCCESS;
      (*di)->USBDeviceClose(di);
    }
    if (di) (*di)->Release(di);
  }
  printf(done ? "re-enumerated %s\n" : "no device %s\n", argv[1]);
  return done ? 0 : 1;
}
