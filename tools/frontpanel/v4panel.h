/*
 *   v4panel *p = v4panel_open("/tmp/panel.bin");   // NULL on failure
 *   v4panel_frame f;
 *   if (v4panel_read(p, &f)) ...                   // f.lamp[V4P_RUN] 0..255
 *   v4panel_set_switches(p, 0173030);
 *   v4panel_press(p, V4P_KEY_EXAM);
 *   v4panel_close(p);
 */
#ifndef V4PANEL_H
#define V4PANEL_H

#ifndef __cplusplus
#include <stdint.h>
#include <string.h>
#else
#include <cstring>
#include <string>
#include <cstdint>
#include <chrono>
#include <stdexcept>
#include <utility>
#endif

#ifdef _WIN32
#include <windows.h>
#else
#include <sched.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#define V4P_MAGIC	"V4PANEL"
#define V4P_MAJOR	1
#define V4P_MINOR	0
#define V4P_FILE_SIZE	8192u
#define V4P_PUBLIC_SIZE	512u
#define V4P_STALE_MS	250

#define V4P_O_MAJOR	8
#define V4P_O_MINOR	10
#define V4P_O_SIZE	12
#define V4P_O_SEQ	64
#define V4P_O_FRAME	68
#define V4P_O_FLAGS	72
#define V4P_O_LAMPS	80
#define V4P_O_ADDRVAL	144
#define V4P_O_DATAVAL	148
#define V4P_O_SWITCHES	256
#define V4P_O_AKNOB	260
#define V4P_O_DKNOB	264
#define V4P_O_TOGGLES	268
#define V4P_O_KEYS	272

#define V4P_NLAMPS	64

enum {
	V4P_ADDRESS = 0, V4P_DATA = 18,
	V4P_AS_USER_I = 36, V4P_AS_SUPER_I, V4P_AS_KERNEL_I, V4P_AS_PROG_PHY,
	V4P_AS_USER_D, V4P_AS_SUPER_D, V4P_AS_KERNEL_D, V4P_AS_CONS_PHY,
	V4P_DS_DATA_PATHS = 44, V4P_DS_UADRS, V4P_DS_BUS_REG, V4P_DS_DISPLAY,
	V4P_ADRS_ERR = 48, V4P_RUN, V4P_PAUSE, V4P_MASTER,
	V4P_USER, V4P_SUPER, V4P_KERNEL, V4P_DATA_REF
};

enum { V4P_AKNOB_USER_I, V4P_AKNOB_SUPER_I, V4P_AKNOB_KERNEL_I,
       V4P_AKNOB_PROG_PHY, V4P_AKNOB_USER_D, V4P_AKNOB_SUPER_D,
       V4P_AKNOB_KERNEL_D, V4P_AKNOB_CONS_PHY, V4P_AKNOB_COUNT };
enum { V4P_DKNOB_DATA_PATHS, V4P_DKNOB_UADRS, V4P_DKNOB_BUS_REG,
       V4P_DKNOB_DISPLAY, V4P_DKNOB_COUNT };

#define V4P_TOG_HALT	1u
#define V4P_TOG_SBUS	2u
#define V4P_TOG_ENABL	4u

enum { V4P_KEY_LOAD_ADRS, V4P_KEY_EXAM, V4P_KEY_CONT, V4P_KEY_START,
       V4P_KEY_DEP, V4P_KEY_REG_EXAM, V4P_KEY_REG_DEP, V4P_KEY_COUNT = 16 };

#if defined(_MSC_VER)
#define V4P_LOAD(p)		((uint32_t)InterlockedCompareExchange((volatile LONG *)(p), 0, 0))
#define V4P_STORE(p, v)		InterlockedExchange((volatile LONG *)(p), (LONG)(v))
#define V4P_FETCH_ADD(p, v)	((uint32_t)InterlockedExchangeAdd((volatile LONG *)(p), (LONG)(v)))
#define V4P_FENCE()		MemoryBarrier()

static inline int v4p_cas(uint32_t *p, uint32_t expected, uint32_t desired)
{
	return (uint32_t)InterlockedCompareExchange((volatile LONG *)p,
						    (LONG)desired,
						    (LONG)expected) == expected;
}
#else
#define V4P_LOAD(p)		__atomic_load_n((p), __ATOMIC_ACQUIRE)
#define V4P_STORE(p, v)		__atomic_store_n((p), (v), __ATOMIC_RELEASE)
#define V4P_FETCH_ADD(p, v)	__atomic_fetch_add((p), (v), __ATOMIC_ACQ_REL)
#define V4P_FENCE()		__atomic_thread_fence(__ATOMIC_SEQ_CST)

static inline int v4p_cas(uint32_t *p, uint32_t expected, uint32_t desired)
{
	return __atomic_compare_exchange_n(p, &expected, desired, 0,
					   __ATOMIC_ACQ_REL,
					   __ATOMIC_ACQUIRE);
}
#endif

typedef struct v4panel {
	uint8_t *base;
#ifdef _WIN32
	HANDLE file, map;
#endif
} v4panel;

typedef struct v4panel_frame {
	uint32_t frame, flags, address, data;
	uint8_t lamp[V4P_NLAMPS];
} v4panel_frame;

#ifdef __cplusplus
extern "C" {
#endif

static inline uint32_t *v4p_u32(uint8_t *b, unsigned off)
{
	return (uint32_t *)(void *)(b + off);
}

static inline int v4p_map(v4panel *p, const char *path)
{
#ifdef _WIN32
	wchar_t w[1024];

	if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 1024)) return -1;
	p->file = CreateFileW(w, GENERIC_READ | GENERIC_WRITE,
			      FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
			      OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (p->file == INVALID_HANDLE_VALUE) return -1;
	p->map = CreateFileMappingW(p->file, NULL, PAGE_READWRITE, 0,
				    V4P_FILE_SIZE, NULL);
	p->base = p->map ? (uint8_t *)MapViewOfFile(p->map, FILE_MAP_ALL_ACCESS,
						    0, 0, V4P_FILE_SIZE) : NULL;
	if (!p->base) {
		if (p->map) CloseHandle(p->map);
		CloseHandle(p->file);
		return -1;
	}
#else
	struct stat st;
	void *m;
	int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);

	if (fd < 0) return -1;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode) ||
	    (st.st_size < (off_t)V4P_FILE_SIZE && ftruncate(fd, V4P_FILE_SIZE))) {
		close(fd);
		return -1;
	}
	m = mmap(NULL, V4P_FILE_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	close(fd);
	if (m == MAP_FAILED) return -1;
	p->base = (uint8_t *)m;
#endif
	return 0;
}

static inline void v4p_unmap(v4panel *p)
{
#ifdef _WIN32
	UnmapViewOfFile(p->base);
	CloseHandle(p->map);
	CloseHandle(p->file);
#else
	munmap(p->base, V4P_FILE_SIZE);
#endif
	p->base = NULL;
}

static inline int v4p_init(uint8_t *b)
{
	uint32_t m0, m1;
	const uint32_t init_tag = 0x21495056u;
	uint16_t major;
	int tries;

	memcpy(&m0, V4P_MAGIC, sizeof m0);
	memcpy(&m1, V4P_MAGIC + 4, sizeof m1);

	for (tries = 0; tries < 10000; tries++) {
		uint32_t cur = V4P_LOAD(v4p_u32(b, 0));

		if (cur == m0) {
			if (V4P_LOAD(v4p_u32(b, 4)) != m1) return -1;
			memcpy(&major, b + V4P_O_MAJOR, sizeof major);
			return major == V4P_MAJOR ? 0 : -1;
		}
		if (cur == 0) {
			if (v4p_cas(v4p_u32(b, 0), 0, init_tag)) {
				uint16_t ver[2] = { V4P_MAJOR, V4P_MINOR };

				memcpy(b + V4P_O_MAJOR, ver, sizeof ver);
				*v4p_u32(b, V4P_O_SIZE) = V4P_PUBLIC_SIZE;
				*v4p_u32(b, V4P_O_DKNOB) = V4P_DKNOB_DISPLAY;
				V4P_STORE(v4p_u32(b, 4), m1);
				V4P_FENCE();
				V4P_STORE(v4p_u32(b, 0), m0);
				return 0;
			}
			continue;
		}
		if (cur == init_tag) {
#ifdef _WIN32
			Sleep(0);
#else
			sched_yield();
#endif
			continue;
		}
		return -1;
	}
	return -1;
}

static inline v4panel *v4panel_open(const char *path)
{
	static v4panel slot[4];
	int i;

	for (i = 0; i < 4; i++) {
		if (slot[i].base) continue;
		if (v4p_map(&slot[i], path)) return NULL;
		if (v4p_init(slot[i].base)) {
			v4p_unmap(&slot[i]);
			return NULL;
		}
		return &slot[i];
	}
	return NULL;
}

static inline void v4panel_close(v4panel *p)
{
	if (p && p->base) v4p_unmap(p);
}

static inline int v4panel_read(v4panel *p, v4panel_frame *out)
{
	uint8_t *b = p->base;
	int tries;

	for (tries = 0; tries < 1000; tries++) {
		uint32_t s = V4P_LOAD(v4p_u32(b, V4P_O_SEQ));

		if (s & 1) continue;
		out->frame = *v4p_u32(b, V4P_O_FRAME);
		out->flags = *v4p_u32(b, V4P_O_FLAGS);
		out->address = *v4p_u32(b, V4P_O_ADDRVAL);
		out->data = *v4p_u32(b, V4P_O_DATAVAL);
		memcpy(out->lamp, b + V4P_O_LAMPS, V4P_NLAMPS);
		V4P_FENCE();
		if (V4P_LOAD(v4p_u32(b, V4P_O_SEQ)) == s) return 1;
	}
	return 0;
}

static inline void v4panel_set_switches(v4panel *p, uint32_t v)
{
	V4P_STORE(v4p_u32(p->base, V4P_O_SWITCHES), v & 0x3ffffu);
}

static inline void v4panel_set_knobs(v4panel *p, uint32_t addr, uint32_t data)
{
	V4P_STORE(v4p_u32(p->base, V4P_O_AKNOB), addr);
	V4P_STORE(v4p_u32(p->base, V4P_O_DKNOB), data);
}

static inline void v4panel_set_toggles(v4panel *p, uint32_t bits)
{
	V4P_STORE(v4p_u32(p->base, V4P_O_TOGGLES), bits);
}

static inline void v4panel_press(v4panel *p, unsigned key)
{
	if (key >= V4P_KEY_COUNT) return;
	V4P_FETCH_ADD(v4p_u32(p->base, V4P_O_KEYS + 4 * key), 1u);
}

#ifdef __cplusplus
}

class V4Panel {
public:
    using Frame = v4panel_frame;
    using Clock = std::chrono::steady_clock;

    static constexpr unsigned LampCount = V4P_NLAMPS;
    static constexpr unsigned KeyCount = V4P_KEY_COUNT;

    enum class Key : unsigned {
        LoadAddress = V4P_KEY_LOAD_ADRS,
        Examine = V4P_KEY_EXAM,
        Continue = V4P_KEY_CONT,
        Start = V4P_KEY_START,
        Deposit = V4P_KEY_DEP,
        RegisterExamine = V4P_KEY_REG_EXAM,
        RegisterDeposit = V4P_KEY_REG_DEP
    };

    enum class AddressKnob : uint32_t {
        UserI = V4P_AKNOB_USER_I,
        SuperI = V4P_AKNOB_SUPER_I,
        KernelI = V4P_AKNOB_KERNEL_I,
        ProgPhy = V4P_AKNOB_PROG_PHY,
        UserD = V4P_AKNOB_USER_D,
        SuperD = V4P_AKNOB_SUPER_D,
        KernelD = V4P_AKNOB_KERNEL_D,
        ConsPhy = V4P_AKNOB_CONS_PHY
    };

    enum class DataKnob : uint32_t {
        DataPaths = V4P_DKNOB_DATA_PATHS,
        UAdrs = V4P_DKNOB_UADRS,
        BusReg = V4P_DKNOB_BUS_REG,
        Display = V4P_DKNOB_DISPLAY
    };

    enum Toggle : uint32_t {
        Halt = V4P_TOG_HALT,
        SBus = V4P_TOG_SBUS,
        Enable = V4P_TOG_ENABL
    };

    struct Knobs {
        uint32_t address = V4P_AKNOB_USER_I;
        uint32_t data = V4P_DKNOB_DISPLAY;
    };

    struct FreshFrame {
        Frame frame{};
        Clock::time_point receivedAt{};

        bool stale() const noexcept {
            return Clock::now() - receivedAt >
                std::chrono::milliseconds(V4P_STALE_MS);
        }
    };

    explicit V4Panel(const std::string& path)
        : panel_(v4panel_open(path.c_str()))
    {
        if (!panel_) {
            throw std::runtime_error(
                "Unable to open or initialize V4 panel: " + path
            );
        }
    }

    ~V4Panel() noexcept {
        close();
    }

    V4Panel(const V4Panel&) = delete;
    V4Panel& operator=(const V4Panel&) = delete;

    V4Panel(V4Panel&& other) noexcept
        : panel_(std::exchange(other.panel_, nullptr)),
          lastFrame_(other.lastFrame_),
          lastFrameTime_(other.lastFrameTime_),
          haveFrame_(other.haveFrame_)
    {
    }

    V4Panel& operator=(V4Panel&& other) noexcept {
        if (this != &other) {
            close();

            panel_ = std::exchange(other.panel_, nullptr);
            lastFrame_ = other.lastFrame_;
            lastFrameTime_ = other.lastFrameTime_;
            haveFrame_ = other.haveFrame_;

            other.haveFrame_ = false;
        }

        return *this;
    }

    bool isOpen() const noexcept {
        return panel_ != nullptr;
    }

    explicit operator bool() const noexcept {
        return isOpen();
    }

    void close() noexcept {
        if (panel_) {
            v4panel_close(panel_);
            panel_ = nullptr;
        }

        haveFrame_ = false;
    }

    bool read(Frame& frame) const {
        if (!panel_ || !v4panel_read(panel_, &frame))
            return false;

        const auto now = Clock::now();

        if (!haveFrame_ || frame.frame != lastFrame_) {
            lastFrame_ = frame.frame;
            lastFrameTime_ = now;
            haveFrame_ = true;
        }

        return true;
    }

    bool read(FreshFrame& result) const {
        Frame frame{};

        if (!read(frame))
            return false;

        result.frame = frame;
        result.receivedAt = lastFrameTime_;

        return true;
    }

    bool isStale() const noexcept {
        if (!haveFrame_)
            return true;

        return Clock::now() - lastFrameTime_ >
            std::chrono::milliseconds(V4P_STALE_MS);
    }

    void setSwitches(uint32_t value) {
        requireOpen();
        v4panel_set_switches(panel_, value);
    }

    void setKnobs(uint32_t address, uint32_t data) {
        requireOpen();
        v4panel_set_knobs(panel_, address, data);
    }

    void setKnobs(AddressKnob address, DataKnob data) {
        setKnobs(
            static_cast<uint32_t>(address),
            static_cast<uint32_t>(data)
        );
    }

    void setToggles(uint32_t bits) {
        requireOpen();
        v4panel_set_toggles(panel_, bits);
    }

    void press(Key key) {
        press(static_cast<unsigned>(key));
    }

    void press(unsigned key) {
        requireOpen();

        if (key >= KeyCount)
            throw std::out_of_range("Invalid V4 panel key");

        v4panel_press(panel_, key);
    }

private:
    v4panel* panel_ = nullptr;

    mutable uint32_t lastFrame_ = 0;
    mutable Clock::time_point lastFrameTime_{};
    mutable bool haveFrame_ = false;

    void requireOpen() const {
        if (!panel_)
            throw std::logic_error("V4 panel is closed");
    }
};
#endif

#endif /* V4PANEL_H */
