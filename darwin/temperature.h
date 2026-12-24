/* AppleSMC read-only user client, selector 2. */
struct smc_message {
  u32 key;
  u8 version_and_limits[24];
  u32 size, type;
  u8 attributes, reserved[3], result, status, command;
  u32 index;
  u8 data[32];
};
_Static_assert(sizeof(struct smc_message) == 80 && offsetof(struct smc_message, data) == 48,
               "unexpected AppleSMC message layout");
static io_connect_t smc;
static struct {
  u32 key, bytes;
} cpu_sensors[128];
static u32 sensor_count;

static int smc_query(struct smc_message request, struct smc_message *reply) {
  size_t bytes = sizeof(*reply);
  return IOConnectCallStructMethod(smc, 2, &request, sizeof(request), reply, &bytes) ==
             KERN_SUCCESS && bytes == sizeof(*reply) && !reply->result;
}
static int smc_read(u32 key, u32 bytes, struct smc_message *reply) {
  return smc_query((struct smc_message){.key = key, .size = bytes, .command = 5}, reply);
}
static void add_cpu_sensor(u32 key) {
  struct smc_message info, sample;
  if (sensor_count == sizeof(cpu_sensors) / sizeof(*cpu_sensors) ||
      !smc_query((struct smc_message){.key = key, .command = 9}, &info))
    return;
  int known = (info.type == 0x666c7420 && info.size == 4) ||  /* flt */
              (info.type == 0x73703738 && info.size == 2);    /* sp78 */
  if (!known || !smc_read(key, info.size, &sample))
    return;
  double value = smc_celsius(sample.data, info.size);
  if (valid_temperature(value)) {
    cpu_sensors[sensor_count].key = key;
    cpu_sensors[sensor_count++].bytes = info.size;
  }
}

#if defined(__arm64__)
/* Older Apple Silicon systems expose CPU thermometers through HID. */
static CFTypeRef hid_client;
static CFMutableArrayRef hid_sensors;
static CFTypeRef (*copy_event)(CFTypeRef, i64, int, i64);
static double (*event_value)(CFTypeRef, i64);

static void discover_hid(void) {
  CFTypeRef (*create)(CFAllocatorRef) = dlsym(RTLD_DEFAULT, "IOHIDEventSystemClientCreate");
  int (*match)(CFTypeRef, CFDictionaryRef) = dlsym(RTLD_DEFAULT, "IOHIDEventSystemClientSetMatching");
  CFArrayRef (*services)(CFTypeRef) = dlsym(RTLD_DEFAULT, "IOHIDEventSystemClientCopyServices");
  CFTypeRef (*property)(CFTypeRef, CFStringRef) = dlsym(RTLD_DEFAULT, "IOHIDServiceClientCopyProperty");
  copy_event = dlsym(RTLD_DEFAULT, "IOHIDServiceClientCopyEvent");
  event_value = dlsym(RTLD_DEFAULT, "IOHIDEventGetFloatValue");
  if (!create || !match || !services || !property || !copy_event || !event_value ||
      !(hid_client = create(NULL)))
    return;
  int page = 0xff00, usage = 5;
  const void *keys[] = {CFSTR("PrimaryUsagePage"), CFSTR("PrimaryUsage")};
  const void *values[] = {CFNumberCreate(NULL, kCFNumberIntType, &page),
                          CFNumberCreate(NULL, kCFNumberIntType, &usage)};
  CFDictionaryRef filter = CFDictionaryCreate(NULL, keys, values, 2,
      &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
  match(hid_client, filter);
  CFRelease(filter);
  CFRelease(values[0]);
  CFRelease(values[1]);
  CFArrayRef list = services(hid_client);
  if (!list) {
    CFRelease(hid_client);
    return;
  }
  hid_sensors = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
  for (CFIndex i = 0; i < CFArrayGetCount(list); ++i) {
    CFTypeRef service = CFArrayGetValueAtIndex(list, i);
    CFStringRef name = property(service, CFSTR("Product"));
    if (!name)
      continue;
    if (CFGetTypeID(name) == CFStringGetTypeID() &&
        (CFStringHasPrefix(name, CFSTR("pACC MTR Temp Sensor")) ||
         CFStringHasPrefix(name, CFSTR("eACC MTR Temp Sensor"))))
      CFArrayAppendValue(hid_sensors, service);
    CFRelease(name);
  }
  CFRelease(list);
  if (!CFArrayGetCount(hid_sensors)) {
    CFRelease(hid_sensors);
    hid_sensors = NULL;
    CFRelease(hid_client);
  }
}
static void discover_smc_keys(void) {
  struct smc_message reply;
  if (!smc_read(0x234b4559, 4, &reply)) /* #KEY */
    return;
  u32 count = __builtin_bswap32(load_le32(reply.data));
  if (count > 65536)
    return;
  for (u32 i = 0; i < count; ++i) {
    if (!smc_query((struct smc_message){.command = 8, .index = i}, &reply))
      continue;
    u32 family = reply.key >> 16;
    if (family == 0x5470 || family == 0x5465 ||  /* Tp, Te */
        (family == 0x5473 && (u8)reply.key != 'P')) /* Ts, excluding proximity */
      add_cpu_sensor(reply.key);
  }
}
#else
static void discover_smc_keys(void) {
  /* Intel CPU die and proximity sensors, in preference order. */
  const u32 keys[] = {0x54433044, 0x54433045, 0x54433046, 0x54433050};
  for (u32 i = 0; i < sizeof(keys) / sizeof(*keys) && !sensor_count; ++i)
    add_cpu_sensor(keys[i]);
}
#endif

static void discover_temperature(void) {
  io_iterator_t iter;
  if (!IOServiceGetMatchingServices(0, IOServiceMatching("AppleSMC"), &iter)) {
    io_service_t service;
    while (!sensor_count && (service = IOIteratorNext(iter))) {
#if defined(__arm64__)
      io_name_t name;
      if (IORegistryEntryGetName(service, name) || !equal(name, "AppleSMCKeysEndpoint")) {
        IOObjectRelease(service);
        continue;
      }
#endif
      if (!IOServiceOpen(service, mach_task_self(), 0, &smc)) {
        discover_smc_keys();
        if (!sensor_count)
          IOServiceClose(smc);
      }
      IOObjectRelease(service);
    }
    IOObjectRelease(iter);
  }
#if defined(__arm64__)
  if (!sensor_count)
    discover_hid();
#endif
}

static void collect_temperature(void) {
  struct temperatures t = {0};
  for (u32 i = 0; i < sensor_count; ++i) {
    struct smc_message reply;
    if (!smc_read(cpu_sensors[i].key, cpu_sensors[i].bytes, &reply))
      continue;
    add_temperature(&t, smc_celsius(reply.data, cpu_sensors[i].bytes));
  }
#if defined(__arm64__)
  for (CFIndex i = 0; hid_sensors && i < CFArrayGetCount(hid_sensors); ++i) {
    CFTypeRef event = copy_event(CFArrayGetValueAtIndex(hid_sensors, i), 15, 0, 0);
    if (!event)
      continue;
    add_temperature(&t, event_value(event, 15 << 16));
    CFRelease(event);
  }
#endif
  if (t.count) {
    latest.value.small[temp_index] = TEMP_BIAS + (u16)(t.sum * 10 / t.count + 0.5);
    set_valid(temp_index);
  }
}
