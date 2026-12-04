/* SweetAudio.driver: ON THE HOSTED iOS, an audio server plug-in (loaded by mediaserverd) that publishes a stereo output device (and a
 * silent input device Apple's routing wants beside it) and sends what is played to the output over TCP (48 kHz, 16-bit, interleaved) to host/audio/audiobridge.c on the Linux host, which owns the speakers.
 * The device's UID and name come from the bundle's Info.plist (SweetUID, SweetName): Apple's VirtualAudio plug-in goes by them
 * (docs/AUDIO.md). The layout of the plug-in follows the AudioServerPlugIn interface; built by .github/workflows/persona-stress.yml. */
#include <CoreAudio/AudioServerPlugIn.h>
#include <CoreFoundation/CoreFoundation.h>
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <mach/mach_time.h>
#include <netinet/in.h>
#include <os/log.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/* MIC: a second device that only ever gives silence. VirtualAudio does not route to the speaker unless the input port it gets from the
 * device with the UID "Hawking" is there too (docs/AUDIO.md) */
enum { PLUGIN = kAudioObjectPlugInObject, DEVICE = 2, STREAM = 3, MIC = 4, MICSTREAM = 5 };
#define RATE 48000.0
#define PERIOD 8192		/* frames between zero time stamps */
#define RING (1 << 17)		/* samples (frames * 2) */

static AudioServerPlugInHostRef host;
static CFStringRef uid, name, micuid;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int running[2];			/* the output, the input */
static uint64_t anchor[2], periods[2];
static double ticks_per_frame;
static int16_t ring[RING];
static _Atomic uint32_t head, tail;	/* written by the IO thread / read by the sender */

static void say(const char *fmt, ...) {
	char b[256];
	va_list v;
	va_start(v, fmt);
	int n = snprintf(b, sizeof b, "sweetaudio: ");
	vsnprintf(b + n, sizeof b - n - 1, fmt, v);
	va_end(v);
	os_log(OS_LOG_DEFAULT, "%{public}s", b);
	int c = open("/dev/console", O_WRONLY | O_NOCTTY);
	if (c >= 0) { strlcat(b, "\n", sizeof b); write(c, b, strlen(b)); close(c); }
}

/* sends the ring to the bridge, connecting when there is something to send */
static void *sender(void *unused) {
	int s = -1, complained = 0;
	for (;;) {
		uint32_t h = atomic_load(&head), t = atomic_load(&tail);
		if (h == t) { usleep(5000); continue; }
		if (s < 0) {
			struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(6501) };
			inet_pton(AF_INET, "192.168.77.1", &a.sin_addr);
			s = socket(AF_INET, SOCK_STREAM, 0);
			int on = 1;
			if (s >= 0) setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
			if (s < 0 || connect(s, (struct sockaddr *)&a, sizeof a)) {
				if (complained++ < 5) say("no bridge: %s", strerror(errno));
				if (s >= 0) close(s);
				s = -1;
				atomic_store(&tail, h);	/* nowhere to play: drop */
				sleep(1);
				continue;
			}
			say("connected to the bridge");
		}
		uint32_t at = t % RING, n = h - t;
		if (n > RING - at) n = RING - at;
		ssize_t w = send(s, ring + at, n * 2, 0);
		if (w <= 0) { close(s); s = -1; continue; }
		atomic_store(&tail, t + (uint32_t)w / 2);
	}
	return unused;
}

static AudioStreamBasicDescription format(void) {
	AudioStreamBasicDescription f = { .mSampleRate = RATE, .mFormatID = kAudioFormatLinearPCM,
		.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagsNativeEndian | kAudioFormatFlagIsPacked,
		.mBytesPerPacket = 8, .mFramesPerPacket = 1, .mBytesPerFrame = 8, .mChannelsPerFrame = 2, .mBitsPerChannel = 32 };
	return f;
}

/* each property asked about that is not there, said once: what Apple's code would like to know about the device */
static void missing(const char *how, AudioObjectID o, const AudioObjectPropertyAddress *a) {
	static struct { AudioObjectID o; UInt32 s, c; } seen[160];
	static int n;
	pthread_mutex_lock(&lock);
	int k = 0;
	while (k < n && !(seen[k].o == o && seen[k].s == a->mSelector && seen[k].c == a->mScope)) k++;
	int new = k == n && n < 160;
	if (new) { seen[n].o = o; seen[n].s = a->mSelector; seen[n].c = a->mScope; n++; }
	pthread_mutex_unlock(&lock);
	if (!new) return;
	UInt32 s = CFSwapInt32HostToBig(a->mSelector), c = CFSwapInt32HostToBig(a->mScope);
	say("%s: no '%.4s' ('%.4s') on object %u", how, (char *)&s, (char *)&c, o);
}

/* one property: its value into buf, its size returned; -1: the object has no such property */
static int property(AudioObjectID o, const AudioObjectPropertyAddress *a, UInt32 qsize, const void *q, void *buf) {
	AudioObjectPropertySelector s = a->mSelector;
	int out = a->mScope == kAudioObjectPropertyScopeOutput, global = a->mScope == kAudioObjectPropertyScopeGlobal;
#define PUT(type, value) do { *(type *)buf = (value); return sizeof(type); } while (0)
#define U32(value) PUT(UInt32, value)
#define STR(value) PUT(CFStringRef, (CFStringRef)CFRetain(value))
	if (o == PLUGIN) switch (s) {
	case kAudioObjectPropertyBaseClass: U32(kAudioObjectClassID);
	case kAudioObjectPropertyClass: U32(kAudioPlugInClassID);
	case kAudioObjectPropertyOwner: U32(kAudioObjectUnknown);
	case kAudioObjectPropertyManufacturer: STR(CFSTR("Sweet"));
	case kAudioObjectPropertyOwnedObjects:
	case kAudioPlugInPropertyDeviceList: { ((UInt32 *)buf)[0] = DEVICE; ((UInt32 *)buf)[1] = MIC; return micuid ? 8 : 4; }
	case kAudioPlugInPropertyBoxList: return 0;
	case kAudioPlugInPropertyTranslateUIDToDevice:
		if (qsize != sizeof(CFStringRef) || !q) U32(kAudioObjectUnknown);
		U32(CFEqual(*(const CFStringRef *)q, uid) ? DEVICE : micuid && CFEqual(*(const CFStringRef *)q, micuid) ? MIC : kAudioObjectUnknown);
	case kAudioPlugInPropertyTranslateUIDToBox: U32(kAudioObjectUnknown);
	case kAudioPlugInPropertyResourceBundle: STR(CFSTR(""));
	}
	int mic = o == MIC || o == MICSTREAM;
	if (mic && !micuid) return -1;
	if (o == DEVICE || o == MIC) switch (s) {
	case kAudioObjectPropertyBaseClass: U32(kAudioObjectClassID);
	case kAudioObjectPropertyClass: U32(kAudioDeviceClassID);
	case kAudioObjectPropertyOwner: U32(PLUGIN);
	case kAudioObjectPropertyName: STR(mic ? micuid : name);
	case kAudioObjectPropertyManufacturer: STR(CFSTR("Sweet"));
	case kAudioDevicePropertyDeviceUID: STR(mic ? micuid : uid);
	case kAudioDevicePropertyModelUID: STR(mic ? micuid : uid);
	case kAudioDevicePropertyTransportType: U32(kAudioDeviceTransportTypeBuiltIn);
	case kAudioDevicePropertyRelatedDevices: U32(o);
	case kAudioDevicePropertyClockDomain: U32(0);
	case kAudioDevicePropertyDeviceIsAlive: U32(1);
	case kAudioDevicePropertyDeviceIsRunning: U32(running[mic] > 0);
	case kAudioDevicePropertyDeviceCanBeDefaultDevice:
	case kAudioDevicePropertyDeviceCanBeDefaultSystemDevice: U32(!mic && (out || global));
	case kAudioDevicePropertyLatency: U32(0);
	case kAudioDevicePropertySafetyOffset: U32(0);
	case kAudioDevicePropertyIsHidden: U32(0);
	case kAudioDevicePropertyZeroTimeStampPeriod: U32(PERIOD);
	case kAudioObjectPropertyOwnedObjects:
	case kAudioDevicePropertyStreams: if (global || (mic ? !out : out)) U32(o + 1); return 0;
	case kAudioObjectPropertyControlList: return 0;
	case kAudioDevicePropertyNominalSampleRate: PUT(Float64, RATE);
	case kAudioDevicePropertyAvailableNominalSampleRates: PUT(AudioValueRange, ((AudioValueRange){ RATE, RATE }));
	case kAudioDevicePropertyPreferredChannelsForStereo: { ((UInt32 *)buf)[0] = 1; ((UInt32 *)buf)[1] = 2; return 8; }
	case kAudioDevicePropertyPreferredChannelLayout: {
		AudioChannelLayout *l = buf;
		size_t n = offsetof(AudioChannelLayout, mChannelDescriptions) + 2 * sizeof(AudioChannelDescription);
		memset(l, 0, n);
		l->mChannelLayoutTag = kAudioChannelLayoutTag_UseChannelDescriptions;
		l->mNumberChannelDescriptions = 2;
		l->mChannelDescriptions[0].mChannelLabel = kAudioChannelLabel_Left;
		l->mChannelDescriptions[1].mChannelLabel = kAudioChannelLabel_Right;
		return (int)n;
	}
	}
	if (o == STREAM || o == MICSTREAM) switch (s) {
	case kAudioObjectPropertyBaseClass: U32(kAudioObjectClassID);
	case kAudioObjectPropertyClass: U32(kAudioStreamClassID);
	case kAudioObjectPropertyOwner: U32(o - 1);
	case kAudioObjectPropertyOwnedObjects: return 0;
	case kAudioStreamPropertyIsActive: U32(1);
	case kAudioStreamPropertyDirection: U32(mic);
	case kAudioStreamPropertyTerminalType: U32(mic ? kAudioStreamTerminalTypeMicrophone : kAudioStreamTerminalTypeSpeaker);
	case kAudioStreamPropertyStartingChannel: U32(1);
	case kAudioStreamPropertyLatency: U32(0);
	case kAudioStreamPropertyVirtualFormat:
	case kAudioStreamPropertyPhysicalFormat: PUT(AudioStreamBasicDescription, format());
	case kAudioStreamPropertyAvailableVirtualFormats:
	case kAudioStreamPropertyAvailablePhysicalFormats:
		PUT(AudioStreamRangedDescription, ((AudioStreamRangedDescription){ format(), { RATE, RATE } }));
	}
	return -1;
}

static AudioServerPlugInDriverInterface table;
static AudioServerPlugInDriverInterface *table_ptr = &table;
static AudioServerPlugInDriverRef driver = &table_ptr;

static HRESULT query(void *d, REFIID iid, LPVOID *out) {
	CFUUIDRef u = CFUUIDCreateFromUUIDBytes(NULL, iid);
	int ok = CFEqual(u, IUnknownUUID) || CFEqual(u, kAudioServerPlugInDriverInterfaceUUID);
	CFRelease(u);
	if (!ok) return E_NOINTERFACE;
	*out = driver;
	return 0;
}
static ULONG addref(void *d) { return 2; }
static ULONG release(void *d) { return 1; }

static OSStatus init(AudioServerPlugInDriverRef d, AudioServerPlugInHostRef h) {
	host = h;
	mach_timebase_info_data_t t;
	mach_timebase_info(&t);
	ticks_per_frame = 1e9 / RATE * t.denom / t.numer;
	pthread_t th;
	pthread_create(&th, NULL, sender, NULL);
	say("initialized");
	return 0;
}
static OSStatus create(AudioServerPlugInDriverRef d, CFDictionaryRef c, const AudioServerPlugInClientInfo *i, AudioObjectID *o) { return kAudioHardwareUnsupportedOperationError; }
static OSStatus destroy(AudioServerPlugInDriverRef d, AudioObjectID o) { return kAudioHardwareUnsupportedOperationError; }
static OSStatus client(AudioServerPlugInDriverRef d, AudioObjectID o, const AudioServerPlugInClientInfo *i) { return 0; }
static OSStatus change(AudioServerPlugInDriverRef d, AudioObjectID o, UInt64 a, void *i) { return 0; }

static Boolean has(AudioServerPlugInDriverRef d, AudioObjectID o, pid_t p, const AudioObjectPropertyAddress *a) {
	_Alignas(16) char b[256];
	int n = property(o, a, 0, NULL, b);
	if (n < 0) missing("has", o, a);
	if (n == (int)sizeof(CFStringRef) && (a->mSelector == kAudioObjectPropertyName || a->mSelector == kAudioObjectPropertyManufacturer ||
	    a->mSelector == kAudioDevicePropertyDeviceUID || a->mSelector == kAudioDevicePropertyModelUID || a->mSelector == kAudioPlugInPropertyResourceBundle))
		CFRelease(*(CFTypeRef *)b);
	return n >= 0;
}
static OSStatus settable(AudioServerPlugInDriverRef d, AudioObjectID o, pid_t p, const AudioObjectPropertyAddress *a, Boolean *out) {
	if (!has(d, o, p, a)) return kAudioHardwareUnknownPropertyError;
	*out = a->mSelector == kAudioDevicePropertyNominalSampleRate || a->mSelector == kAudioStreamPropertyVirtualFormat ||
	       a->mSelector == kAudioStreamPropertyPhysicalFormat || a->mSelector == kAudioStreamPropertyIsActive;
	return 0;
}
static int is_string(AudioObjectPropertySelector s) {
	return s == kAudioObjectPropertyName || s == kAudioObjectPropertyManufacturer || s == kAudioDevicePropertyDeviceUID ||
	       s == kAudioDevicePropertyModelUID || s == kAudioPlugInPropertyResourceBundle;
}
static OSStatus size(AudioServerPlugInDriverRef d, AudioObjectID o, pid_t p, const AudioObjectPropertyAddress *a, UInt32 qs, const void *q, UInt32 *out) {
	_Alignas(16) char b[256];
	int n = property(o, a, qs, q, b);
	if (n < 0) { missing("size", o, a); return kAudioHardwareUnknownPropertyError; }
	if (is_string(a->mSelector)) CFRelease(*(CFTypeRef *)b);
	*out = n;
	return 0;
}
static OSStatus get(AudioServerPlugInDriverRef d, AudioObjectID o, pid_t p, const AudioObjectPropertyAddress *a, UInt32 qs, const void *q, UInt32 room, UInt32 *used, void *out) {
	_Alignas(16) char b[256];
	int n = property(o, a, qs, q, b);
	if (n < 0) {
		missing("get", o, a);
		return kAudioHardwareUnknownPropertyError;
	}
	if ((UInt32)n > room) {
		if (is_string(a->mSelector)) { CFRelease(*(CFTypeRef *)b); return kAudioHardwareBadPropertySizeError; }
		n = room;
	}
	memcpy(out, b, n);
	*used = n;
	return 0;
}
static OSStatus set(AudioServerPlugInDriverRef d, AudioObjectID o, pid_t p, const AudioObjectPropertyAddress *a, UInt32 qs, const void *q, UInt32 n, const void *in) {
	return has(d, o, p, a) ? 0 : kAudioHardwareUnknownPropertyError;	/* the one format and rate there are */
}

static OSStatus start(AudioServerPlugInDriverRef d, AudioObjectID o, UInt32 c) {
	pthread_mutex_lock(&lock);
	if (!running[o == MIC]++) { anchor[o == MIC] = mach_absolute_time(); periods[o == MIC] = 0; say("start %u", o); }
	pthread_mutex_unlock(&lock);
	return 0;
}
static OSStatus stop(AudioServerPlugInDriverRef d, AudioObjectID o, UInt32 c) {
	pthread_mutex_lock(&lock);
	if (running[o == MIC] && !--running[o == MIC]) say("stop %u", o);
	pthread_mutex_unlock(&lock);
	return 0;
}
static OSStatus zero(AudioServerPlugInDriverRef d, AudioObjectID o, UInt32 c, Float64 *sample, UInt64 *time, UInt64 *seed) {
	pthread_mutex_lock(&lock);
	int m = o == MIC;
	double step = ticks_per_frame * PERIOD;
	while (mach_absolute_time() >= anchor[m] + (uint64_t)((periods[m] + 1) * step)) periods[m]++;
	*sample = (Float64)periods[m] * PERIOD;
	*time = anchor[m] + (uint64_t)(periods[m] * step);
	*seed = 1;
	pthread_mutex_unlock(&lock);
	return 0;
}
static OSStatus will(AudioServerPlugInDriverRef d, AudioObjectID o, UInt32 c, UInt32 op, Boolean *yes, Boolean *inplace) {
	*yes = op == (o == MIC ? kAudioServerPlugInIOOperationReadInput : kAudioServerPlugInIOOperationWriteMix);
	*inplace = 1;
	return 0;
}
static OSStatus around(AudioServerPlugInDriverRef d, AudioObjectID o, UInt32 c, UInt32 op, UInt32 n, const AudioServerPlugInIOCycleInfo *i) { return 0; }
static OSStatus io(AudioServerPlugInDriverRef d, AudioObjectID o, AudioObjectID s, UInt32 c, UInt32 op, UInt32 frames, const AudioServerPlugInIOCycleInfo *i, void *main, void *second) {
	if (op == kAudioServerPlugInIOOperationReadInput && o == MIC) memset(main, 0, frames * 8);
	if (op != kAudioServerPlugInIOOperationWriteMix || o != DEVICE) return 0;
	const float *in = main;
	uint32_t h = atomic_load(&head), t = atomic_load(&tail);
	if (frames * 2 > RING - (h - t)) return 0;
	for (uint32_t k = 0; k < frames * 2; k++) {
		float v = in[k];
		ring[(h + k) % RING] = v >= 1 ? 32767 : v <= -1 ? -32767 : (int16_t)(v * 32767);
	}
	atomic_store(&head, h + frames * 2);
	return 0;
}

static AudioServerPlugInDriverInterface table = {
	NULL, query, addref, release, init, create, destroy, client, client, change, change,
	has, settable, size, get, set, start, stop, zero, will, around, io, around
};

__attribute__((visibility("default"))) void *SweetAudioFactory(CFAllocatorRef allocator, CFUUIDRef type) {
	if (!CFEqual(type, kAudioServerPlugInTypeUUID)) return NULL;
	CFBundleRef b = CFBundleGetBundleWithIdentifier(CFSTR("org.sweet.audio"));
	uid = b ? CFBundleGetValueForInfoDictionaryKey(b, CFSTR("SweetUID")) : NULL;
	name = b ? CFBundleGetValueForInfoDictionaryKey(b, CFSTR("SweetName")) : NULL;
	micuid = b ? CFBundleGetValueForInfoDictionaryKey(b, CFSTR("SweetInputUID")) : NULL;
	if (micuid) CFRetain(micuid);
	if (!uid) uid = CFSTR("Speaker");
	if (!name) name = CFSTR("Speaker");
	CFRetain(uid);
	CFRetain(name);
	say("loaded");
	return driver;
}
