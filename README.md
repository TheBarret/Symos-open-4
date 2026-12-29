# Symos `0.4.0`
*64bits, single-thread, monolithic kernel, a 4th generation of the Symbiote kernel.*  

Symos-open is a small, bootable x86-64 hobby kernel for experimenting with operating-system internals. It is an intentionally evolving side project: features are added gradually, APIs and behavior may change, and there is no fixed product roadmap or compatibility promise.

The project is primarily a learning and experimentation platform for low-level C and assembly code. It does not aim to replace a general-purpose operating system.

### Features

- **Boot and architecture:**
  Boots through Limine in BIOS or UEFI mode, with GDT, 256-vector IDT, PIC, LAPIC platform support, CPU/CPUID/TSC detection, and a panic/crash reporter.
- **Memory:**
  Limine memory-map parsing, physical memory manager, virtual memory manager, HHDM-based physical-address access, and a custom heap.
- **Devices:**
  `PS/2` keyboard and mouse, PIT timer, CMOS RTC, PCI enumeration, serial console, and framebuffer control using a muxer.
- **Kernel services:**
  Interrupt handling, kernel logging, formatted output, a cooperative task/loop scheduler, shell command dispatch, and extension initialization by priority.
- **Ramfs:**
  In-memory VFS with directories, files, handles, append/truncate behavior, seeking, unlinking, path normalization, and shell commands such as ls, cd, cat, catn, and rm.
- **Networking:**
  PCI discovery and Intel E1000e driver support, `Ethernet/ARP/ICMP`, experimental `ICMP Chat` uses ICMP packets as infrastructure.
- **Interactive shell:**
  A terminal with command lookup, typed arguments, usage reporting, command help and system diagnostics.
- **Composite renderer:** A 2D composition render library.
- **Display Muxer:** A display management acting as memory muxer between discrete graphical `comp_surface` buffers projecting on the Limine frame buffer.

## Building and running

The top-level Makefile builds a bootable ISO and can run it in QEMU.

Install the usual GNU/Linux build tools, a C compiler, NASM, QEMU, Xorriso, Git, Make, and curl. From the repository root:

```sh
./kernel/get-deps
make
make run
```

Useful targets:

```sh
make run-bios       # BIOS boot
make run-serial     # BIOS boot with serial output and no graphical window
make run            # UEFI boot using an automatically downloaded OVMF image
make clean
make distclean
```

**For network capability**, there are a few things you need to setup in your host.  

Allowing user-level unix accounts to interact with low-level ICMP packets.   
  `sudo sysctl -w net.ipv4.ping_group_range="0 2147483647"`  

For the kernel to tap on the network (`10.0.2.1/24`) it depends on a `tap0` interface:  
```
  sudo ip tuntap add tap0 mode tap user $USER && \
  sudo ip addr add 10.0.2.1/24 dev tap0 && \
  sudo ip link set tap0 up
```
*These are not permanent, after a reboot it will default back to normal.*  

---

<img width="411" height="270" alt="splash" src="https://github.com/user-attachments/assets/a382576c-f0c1-4254-bd39-26a3fdd3b308" />
<img width="411" height="270" alt="image" src="https://github.com/user-attachments/assets/3f09ae6f-c448-4315-a713-64ef38d36fb6" />


### Kernel Inspection

<img width="411" height="270" alt="insp" src="https://github.com/user-attachments/assets/1ce97882-7d57-4889-8c93-9ede0766f023" />
<img width="411" height="270" alt="insp" src="https://github.com/user-attachments/assets/e77dcae9-1a17-4a55-adce-6dc3e185ebc9" />

### Service Inspections

<img width="411" height="270" alt="insp" src="https://github.com/user-attachments/assets/af48cd2c-06fe-4a52-9917-0180d1557319" />
<img width="411" height="270" alt="insp" src="https://github.com/user-attachments/assets/0f877c33-d437-43a0-ac2b-98a05164fabd" />

### 2D Composite Renderer

<img width="411" height="270" alt="image" src="https://github.com/user-attachments/assets/42001d27-46ec-45cb-af3a-47b27bdf403c" />
<img width="411" height="270" alt="image" src="https://github.com/user-attachments/assets/06e0924d-486f-42b6-8202-332874125212" />

### ICMP Chat (Experimental)

The kernel automatically primes the chat capability if network is configured.  
A connectionless chat server feature making use of low-level `ICMP` reply packets to piggyback transmission information.  

**Test client** application with source provided at: `/tools/symchat.c`  

Header layout, big-endian framing:  
```
   0 magic[4]   | 4 version  | 5 kind
   6 flags      | 7 channel  | 8 boot_id(4)
   12 number(4) | 16 time(4) | 20 post_id(2)
   22 length(2) | 24 nick[8] | 32 text[224]
```

<img width="411" height="270" alt="chat" src="https://github.com/user-attachments/assets/2ff04dd3-e9de-4f9d-ab19-d530ba834d8d" />
<img width="389" height="214" alt="image" src="https://github.com/user-attachments/assets/07f21b3a-8ae0-4f08-9555-462b2cd9eb0f" />


---
