#include "tusb.h"
#define EPNUM_CDC_NOTIF 0x81
#define EPNUM_CDC_OUT 0x02
#define EPNUM_CDC_IN 0x82
#define EPNUM_MOUSE 0x83
#define EPNUM_KEYBOARD 0x84
static const tusb_desc_device_t device = {
 .bLength=sizeof(tusb_desc_device_t),.bDescriptorType=TUSB_DESC_DEVICE,.bcdUSB=0x0200,
 .bDeviceClass=TUSB_CLASS_MISC,.bDeviceSubClass=MISC_SUBCLASS_COMMON,.bDeviceProtocol=MISC_PROTOCOL_IAD,
 .bMaxPacketSize0=CFG_TUD_ENDPOINT0_SIZE,.idVendor=0xCafe,.idProduct=0x4011,.bcdDevice=0x0100,
 .iManufacturer=1,.iProduct=2,.iSerialNumber=3,.bNumConfigurations=1
};
uint8_t const *tud_descriptor_device_cb(void){return (uint8_t const*)&device;}
static const uint8_t hid_mouse[] = {TUD_HID_REPORT_DESC_MOUSE()};
static const uint8_t hid_keyboard[] = {TUD_HID_REPORT_DESC_KEYBOARD()};
uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance){return instance==0?hid_mouse:hid_keyboard;}
enum {ITF_CDC=0,ITF_CDC_DATA,ITF_MOUSE,ITF_KEYBOARD,ITF_COUNT};
#define CONFIG_LEN (TUD_CONFIG_DESC_LEN+TUD_CDC_DESC_LEN+2*TUD_HID_DESC_LEN)
static const uint8_t config[] = {
 TUD_CONFIG_DESCRIPTOR(1,ITF_COUNT,0,CONFIG_LEN,0,100),
 TUD_CDC_DESCRIPTOR(ITF_CDC,4,EPNUM_CDC_NOTIF,8,EPNUM_CDC_OUT,EPNUM_CDC_IN,64),
 TUD_HID_DESCRIPTOR(ITF_MOUSE,5,HID_ITF_PROTOCOL_MOUSE,sizeof(hid_mouse),EPNUM_MOUSE,16,1),
 TUD_HID_DESCRIPTOR(ITF_KEYBOARD,6,HID_ITF_PROTOCOL_KEYBOARD,sizeof(hid_keyboard),EPNUM_KEYBOARD,16,1)
};
uint8_t const *tud_descriptor_configuration_cb(uint8_t index){(void)index;return config;}
static const char *names[]={"","Screeen Development","Screeen USB HID Bridge","0001","Screeen CDC","Screeen Mouse","Screeen Keyboard"};
static uint16_t desc_str[32];
uint16_t const *tud_descriptor_string_cb(uint8_t index,uint16_t langid){(void)langid;
 if(index==0){desc_str[1]=0x0409;desc_str[0]=(TUSB_DESC_STRING<<8)|4;return desc_str;}
 if(index>=sizeof(names)/sizeof(names[0]))return NULL;
 const char *s=names[index];unsigned n=0;while(s[n]&&n<31){desc_str[n+1]=(uint8_t)s[n];n++;}
 desc_str[0]=(TUSB_DESC_STRING<<8)|(2*n+2);return desc_str;
}
