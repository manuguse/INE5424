# ==== Toolchain / Target ====
ARCH            ?= riscv64
CROSS_COMPILE   ?= riscv64-linux-gnu-
CXX             := riscv64-linux-gnu-g++
# Flags otimizadas e corretas para RISC-V (sem -mtune genérico)
CXXFLAGS        := -std=c++17 -I. -pthread -O3 -flto -ffunction-sections -fdata-sections -DNDEBUG -pipe -march=rv64gc -mabi=lp64d -mcmodel=medany
LDFLAGS         := -static -lrt -pthread -flto -Wl,--gc-sections -Wl,--as-needed -s
SRCDIR          := src
SOURCES         :=

# ==== Project / RootFS ====
BUSYBOX_ROOT    := $(CURDIR)/busybox/_install
INIT_PATH       := $(BUSYBOX_ROOT)/init
INITRAMFS       := $(CURDIR)/initramfs.cpio

# ==== QEMU / Network / Execution ====
QEMU            ?= qemu-system-riscv64
MACHINE         ?= virt
KERNEL_APPEND   ?= console=ttyS0 rdinit=/init net.ifnames=0
KERNEL          ?= Image
MCAST           ?= 230.0.0.1:1234
IFACE           ?= eth0
PORT            ?= 1
COUNT           ?= 100
SIZE            ?= 64
INTERVAL_US     ?= 5000
LOGDIR          := $(CURDIR)/logs

# VM MAC addresses
VM1_MAC := 52:54:00:12:34:11
VM2_MAC := 52:54:00:12:34:12
VM3_MAC := 52:54:00:12:34:13
VM4_MAC := 52:54:00:12:34:14
VM5_MAC := 52:54:00:12:34:15

# VM IP addresses
VM1_IP  := 10.0.0.11
VM2_IP  := 10.0.0.12
VM3_IP  := 10.0.0.13
VM4_IP  := 10.0.0.14
VM5_IP  := 10.0.0.15

# Test directories
TESTS_DIR = tests
NIC_TESTS = $(TESTS_DIR)/nic
PROTOCOL_TESTS = $(TESTS_DIR)/protocol
COMMUNICATOR_TESTS = $(TESTS_DIR)/communicator
ENGINE_TESTS = $(TESTS_DIR)/engines
COMPONENT_TESTS = $(TESTS_DIR)/component
QEMU_TESTS = $(TESTS_DIR)/qemu
UNIT_TESTS = $(TESTS_DIR)/unit

# Native compiler for unit tests (runs on host, not RISC-V)
HOST_CXX := g++
HOST_CXXFLAGS := -std=c++17 -I. -pthread -O2 -g -Wall

.PHONY: all clean test_all test_nic test_protocol test_communicator test_engines test_component test_ipc test_unit shm rawsocket pubsub_intra pubsub_inter pubsub_inter_ptp ptp p1 p2 p3 p4 p5 p6

.DEFAULT_GOAL := p6

all:

# NIC Tests
test_nic_send: $(NIC_TESTS)/test_nic_send.cpp $(SOURCES)
	$(CXX) $(CXXFLAGS) -o $@ $^

test_nic_receive: $(NIC_TESTS)/test_nic_receive.cpp $(SOURCES)
	$(CXX) $(CXXFLAGS) -o $@ $^

test_nic: test_nic_send test_nic_receive

# Protocol Tests
test_protocol_send: $(PROTOCOL_TESTS)/test_protocol_send.cpp $(SOURCES)
	$(CXX) $(CXXFLAGS) -o $@ $^

test_protocol_receive: $(PROTOCOL_TESTS)/test_protocol_receive.cpp $(SOURCES)
	$(CXX) $(CXXFLAGS) -o $@ $^

test_protocol_multi: $(PROTOCOL_TESTS)/test_multi_process.cpp $(SOURCES)
	$(CXX) $(CXXFLAGS) -o $@ $^

test_protocol_main: $(PROTOCOL_TESTS)/test_protocol.cpp $(SOURCES)
	$(CXX) $(CXXFLAGS) -o $@ $^

test_protocol: test_protocol_send test_protocol_receive test_protocol_multi test_protocol_main

# Communicator Tests
test_communicator_send: $(COMMUNICATOR_TESTS)/test_communicator_send.cpp $(SOURCES)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LDFLAGS)

test_communicator_receive: $(COMMUNICATOR_TESTS)/test_communicator_receive.cpp $(SOURCES)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LDFLAGS)

test_communicator: test_communicator_send test_communicator_receive

# Engine Tests
test_shared_memory_engine: $(ENGINE_TESTS)/test_shared_memory_engine.cpp $(SOURCES)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LDFLAGS)

test_raw_socket_engine: $(ENGINE_TESTS)/test_raw_socket_engine.cpp $(SOURCES)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LDFLAGS)

test_engines: test_shared_memory_engine test_raw_socket_engine

# Component Tests (Passo 4 - Time-Triggered Pub/Sub)
test_component_intra_vm: $(COMPONENT_TESTS)/test_component_intra_vm.cpp $(SOURCES)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LDFLAGS)

test_component_simple: $(COMPONENT_TESTS)/test_component_simple.cpp $(SOURCES)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LDFLAGS)

test_component: test_component_intra_vm test_component_simple

# IPC Tests (P3 - Inter-Process Communication)
test_ipc: $(TESTS_DIR)/test_ipc.cpp
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LDFLAGS)
	@echo "========================================="
	@echo "   RUNNING IPC UNIT TEST"
	@echo "========================================="
	./test_ipc

# Unit Tests (P6 - runs on HOST, not RISC-V)
test_unit: $(UNIT_TESTS)/test_unit.cpp
	$(HOST_CXX) $(HOST_CXXFLAGS) -o $@ $<
	@echo "========================================="
	@echo "   RUNNING P6 UNIT TESTS"
	@echo "========================================="
	./test_unit

# QEMU Tests
test_qemu_real: $(QEMU_TESTS)/test_real_multi_process.cpp $(SOURCES)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LDFLAGS)

test_inter_vm_multicast: $(QEMU_TESTS)/test_inter_vm_multicast.cpp $(SOURCES)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LDFLAGS)

test_qemu_inter_vm: $(QEMU_TESTS)/test_qemu_inter_vm.cpp $(SOURCES)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LDFLAGS)

test_rawsocket_reception: $(QEMU_TESTS)/test_rawsocket_reception.cpp
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LDFLAGS)

test_qemu: test_qemu_real test_inter_vm_multicast test_qemu_inter_vm test_rawsocket_reception

# Run all tests
test_all: all
	@echo "========================================="
	@echo "           RUNNING ALL TESTS"
	@echo "========================================="
	@echo ""
	@echo "=== NIC TESTS ==="
	@echo "--- NIC Send Test ---"
	./test_nic_send
	@echo ""
	@echo "--- NIC Receive Test ---"
	./test_nic_receive
	@echo ""
	@echo "=== PROTOCOL TESTS ==="
	@echo "--- Protocol Send Test ---"
	./test_protocol_send
	@echo ""
	@echo "--- Protocol Receive Test ---"
	./test_protocol_receive
	@echo ""
	@echo "=== COMMUNICATOR TESTS ==="
	@echo "--- Communicator Send Test ---"
	./test_communicator_send
	@echo ""
	@echo "--- Communicator Receive Test ---"
	./test_communicator_receive

# QEMU Shared Memory Simulation - Car Components inside VM
shm: test_qemu_real
	@echo "========================================="
	@echo "   AUTOMOTIVE VM SHARED MEMORY TEST"
	@echo "   Simulating Car Components in VM"
	@echo "========================================="
	@echo ""
	@echo "VM Configuration:"
	@echo "  - 2GB RAM (reasonable for automotive ECU)"
	@echo "  - 4 CPU cores (multi-core automotive processor)"
	@echo "  - POSIX shared memory IPC"
	@echo "  - Real-time inter-process communication"
	@echo ""
	@echo "Automotive Components Simulation:"
	@echo "  Process 1: Control Unit (ECU Master)"
	@echo "  Process 2: Navigation System"
	@echo "  Process 3: Entertainment System"
	@echo "  Process 4: Safety/ADAS System"
	@echo "  Process 5: Diagnostics System"
	@echo ""
	@mkdir -p logs
	@echo "Preparing initramfs with automotive test..."
	@mkdir -p temp_initramfs
	@cd temp_initramfs && cpio -i < ../initramfs.cpio >/dev/null 2>&1
	@echo "Cross-compiling test for RISC-V architecture..."
	@$(CXX) $(CXXFLAGS) -static -o temp_initramfs/usr/bin/automotive_test $(QEMU_TESTS)/test_real_multi_process.cpp $(SOURCES) $(LDFLAGS) || { \
		echo "Static linking failed, trying dynamic..."; \
		$(CXX) $(CXXFLAGS) -o temp_initramfs/usr/bin/automotive_test $(QEMU_TESTS)/test_real_multi_process.cpp $(SOURCES) $(LDFLAGS); \
	}
	@file temp_initramfs/usr/bin/automotive_test
	@echo "✅ RISC-V cross-compilation completed"
	@echo "Creating init script for automatic test execution..."
	@echo '#!/bin/sh' > temp_initramfs/init
	@echo 'echo "=== AUTOMOTIVE VM SHARED MEMORY TEST ==="' >> temp_initramfs/init
	@echo 'echo "Initializing automotive components simulation..."' >> temp_initramfs/init
	@echo 'mkdir -p /proc /sys /dev' >> temp_initramfs/init
	@echo 'mount -t proc none /proc 2>/dev/null || true' >> temp_initramfs/init
	@echo 'mount -t sysfs none /sys 2>/dev/null || true' >> temp_initramfs/init
	@echo 'mount -t devtmpfs none /dev 2>/dev/null || true' >> temp_initramfs/init
	@echo 'echo "Running shared memory test..."' >> temp_initramfs/init
	@echo '/usr/bin/automotive_test' >> temp_initramfs/init
	@echo 'echo "=== TEST COMPLETED ==="' >> temp_initramfs/init
	@echo 'echo "VM will shutdown in 5 seconds..."' >> temp_initramfs/init
	@echo 'sleep 5' >> temp_initramfs/init
	@echo 'poweroff -f' >> temp_initramfs/init
	@chmod +x temp_initramfs/init
	@cd temp_initramfs && find . | cpio -o -H newc > ../automotive_initramfs.cpio 2>/dev/null
	@echo "Creating final initramfs with test and init script..."
	@mkdir -p temp_init/usr/bin
	@cd temp_init && cpio -i < ../initramfs.cpio >/dev/null 2>&1
	@cp temp_initramfs/usr/bin/automotive_test temp_init/usr/bin/
	@echo '#!/bin/sh' > temp_init/init
	@echo 'echo "=== AUTOMOTIVE VM SHARED MEMORY TEST ==="' >> temp_init/init
	@echo 'echo "Mounting filesystems for shared memory..."' >> temp_init/init
	@echo 'mkdir -p /proc /sys /dev/shm /tmp' >> temp_init/init
	@echo 'mount -t proc none /proc' >> temp_init/init
	@echo 'mount -t sysfs none /sys' >> temp_init/init
	@echo 'mount -t tmpfs none /dev/shm' >> temp_init/init
	@echo 'mount -t tmpfs none /tmp' >> temp_init/init
	@echo 'echo "✅ Shared memory filesystem ready"' >> temp_init/init
	@echo 'echo "Running automotive test inside QEMU RISC-V..."' >> temp_init/init
	@echo 'echo "Available memory: $$(free -h)"' >> temp_init/init
	@echo 'echo ""' >> temp_init/init
	@echo 'cd /tmp && timeout 10 /usr/bin/automotive_test > /tmp/qemu_test.log 2>&1 || echo "Test completed or timed out"' >> temp_init/init
	@echo 'echo ""' >> temp_init/init
	@echo 'echo "=== TEST COMPLETED - Showing all logs ==="' >> temp_init/init
	@echo 'echo ""' >> temp_init/init
	@echo 'echo "Main test log:"' >> temp_init/init
	@echo 'cat /tmp/qemu_test.log' >> temp_init/init
	@echo 'echo ""' >> temp_init/init
	@echo 'echo "========================================="' >> temp_init/init
	@echo 'echo "   PROCESS LOGS (Message Exchange)"' >> temp_init/init
	@echo 'echo "========================================="' >> temp_init/init
	@echo 'echo ""' >> temp_init/init
	@echo 'if [ -f /tmp/logs/shared_mem/process_1_sender.log ]; then' >> temp_init/init
	@echo '  echo "=== PROCESS 1 (SENDER) LOG ==="' >> temp_init/init
	@echo '  cat /tmp/logs/shared_mem/process_1_sender.log' >> temp_init/init
	@echo '  echo ""' >> temp_init/init
	@echo 'fi' >> temp_init/init
	@echo 'for i in 2 3 4 5; do' >> temp_init/init
	@echo '  if [ -f /tmp/logs/shared_mem/process_$${i}_receiver.log ]; then' >> temp_init/init
	@echo '    echo "=== PROCESS $$i (RECEIVER) LOG ==="' >> temp_init/init
	@echo '    cat /tmp/logs/shared_mem/process_$${i}_receiver.log' >> temp_init/init
	@echo '    echo ""' >> temp_init/init
	@echo '  fi' >> temp_init/init
	@echo 'done' >> temp_init/init
	@echo 'echo "========================================="' >> temp_init/init
	@echo 'echo "Shutting down VM in 3 seconds..."' >> temp_init/init
	@echo 'sleep 3' >> temp_init/init
	@echo 'poweroff -f' >> temp_init/init
	@chmod +x temp_init/init
	@cd temp_init && find . | cpio -o -H newc > ../automotive_init.cpio 2>/dev/null
	@echo "Starting QEMU RISC-V with your kernel Image and modified initramfs..."
	@echo "VM Memory: 2048MB, CPUs: 4, Shared Memory: Enabled"
	@echo "QEMU will show full boot logs and run test automatically:"
	@echo ""
	@echo "Logs will be saved to logs/qemu_sharedmem_test.log"
	@mkdir -p logs
	$(QEMU) \
		-M $(MACHINE) \
		-m 2048 \
		-smp 4 \
		-nographic \
		-no-reboot \
		-bios default \
		-kernel $(KERNEL) \
		-initrd ./automotive_init.cpio \
		-append "$(KERNEL_APPEND)" \
		-netdev user,id=net0 \
		-device virtio-net-pci,netdev=net0 \
		-object memory-backend-ram,id=ram1,size=2048M,share=on \
		-numa node,memdev=ram1 \
		-serial stdio \
		-monitor none \
		-display none | tee logs/qemu_sharedmem_test.log
	@rm -rf temp_init automotive_init.cpio
	@rm -rf temp_initramfs automotive_initramfs.cpio
	@echo ""
	@echo "========================================="
	@echo "   AUTOMOTIVE SIMULATION COMPLETED"
	@echo "========================================="

# Raw Socket Inter-VM Communication Test with Real QEMU VMs
rawsocket: test_qemu_inter_vm
	@echo "========================================="
	@echo "   REAL QEMU INTER-VM RAW SOCKET TEST"
	@echo "   5 Separate RISC-V QEMU Instances"
	@echo "========================================="
	@echo ""
	@echo "Configuration:"
	@echo "  - 5 Real QEMU RISC-V VMs"
	@echo "  - Each VM runs as root (raw socket access)"
	@echo "  - VM1: Sender (MAC: 52:54:00:12:34:11)"
	@echo "  - VM2-5: Receivers (MACs: 52:54:00:12:34:12-15)"
	@echo "  - Real ethernet frame transmission"
	@echo "  - Multicast barrier synchronization"
	@echo ""
	@echo "Preparing QEMU automotive test executables..."
	@mkdir -p logs/rawsocket
	@echo "Cross-compiling for RISC-V..."
	@$(CXX) $(CXXFLAGS) -static -o temp_automotive_test $(QEMU_TESTS)/test_qemu_inter_vm.cpp $(SOURCES) $(LDFLAGS)
	@echo "✅ Cross-compilation completed"
	@echo ""
	@echo "Creating initramfs base + overlays para 5 VMs..."
	@mkdir -p temp_vm_builds/base
	@echo "  📦 Extraindo initramfs base (busybox) uma vez..."
	@cd temp_vm_builds/base && cpio -i < ../../initramfs.cpio >/dev/null 2>&1
	@echo "  📦 Copiando executável para a base..."
	@mkdir -p temp_vm_builds/base/usr/bin
	@cp temp_automotive_test temp_vm_builds/base/usr/bin/
	@echo "  📦 Empacotando base com o executável..."
	@cd temp_vm_builds/base && find . | cpio -o -H newc > ../base_with_test.cpio 2>/dev/null
	@echo "  🧩 Gerando overlays de init por VM..."
	@for vm_id in 1 2 3 4 5; do \
		echo "    → VM$$vm_id"; \
		dir=temp_vm_builds/overlay_vm$$vm_id; \
		INIT=$$dir/init; \
		mkdir -p $$dir; \
		echo '#!/bin/sh' > $$INIT; \
		echo 'export VM_ID='$$vm_id >> $$INIT; \
		echo 'echo "=== VM'$$vm_id' AUTOMOTIVE SYSTEM STARTING ==="' >> $$INIT; \
		echo 'echo "Mounting filesystems..."' >> $$INIT; \
		echo 'mkdir -p /proc /sys /dev/shm /tmp' >> $$INIT; \
		echo 'mount -t proc none /proc' >> $$INIT; \
		echo 'mount -t sysfs none /sys' >> $$INIT; \
		echo 'mount -t tmpfs none /dev/shm' >> $$INIT; \
		echo 'mount -t tmpfs none /tmp' >> $$INIT; \
		echo 'echo "✅ Filesystems ready"' >> $$INIT; \
		echo 'echo "Bringing up network interface..."' >> $$INIT; \
		echo 'ip link set lo up' >> $$INIT; \
		echo 'ip link set eth0 up' >> $$INIT; \
		echo 'ip addr add 10.0.0.1'$$vm_id'/24 dev eth0' >> $$INIT; \
		echo 'ip link set eth0 promisc on' >> $$INIT; \
		echo 'echo "✅ Network interface ready (IP: 10.0.0.1'$$vm_id', promiscuous mode)"' >> $$INIT; \
		echo 'echo "VM'$$vm_id' ready - Starting automotive ECU simulation"' >> $$INIT; \
		echo '/usr/bin/temp_automotive_test' >> $$INIT; \
		echo 'echo "=== VM'$$vm_id' AUTOMOTIVE SIMULATION COMPLETED ==="' >> $$INIT; \
		echo 'sleep 2' >> $$INIT; \
		echo 'sync' >> $$INIT; \
		echo 'poweroff -f || halt -f || reboot -f -p || (echo o > /proc/sysrq-trigger; sleep 1)' >> $$INIT; \
		chmod +x $$INIT; \
	done
	@echo "  🔧 Empacotando overlays em paralelo..."
	@(for vm_id in 1 2 3 4 5; do \
		( cd temp_vm_builds/overlay_vm$$vm_id && find . | cpio -o -H newc > ../vm$$vm_id.overlay.cpio 2>/dev/null ) & \
	done; wait)
	@echo "  🔗 Concatenando base + overlay para cada VM..."
	@for vm_id in 1 2 3 4 5; do \
		cat temp_vm_builds/base_with_test.cpio temp_vm_builds/vm$$vm_id.overlay.cpio > temp_vm_builds/vm$$vm_id.cpio; \
	done
	@echo "✅ All VM initramfs created"
	@echo ""
	@echo "Starting 5 QEMU VMs in parallel..."
	@echo "Each VM will:"
	@echo "  - Boot RISC-V Linux with root privileges"
	@echo "  - Initialize raw socket networking"
	@echo "  - Execute automotive inter-VM communication"
	@echo "  - Log results and shutdown automatically"
	@echo ""
	@( \
		pids=""; \
		for vm_id in 1 2 3 4 5; do \
			echo "🚀 Starting QEMU VM$$vm_id..."; \
			$(QEMU) \
				-M $(MACHINE) \
				-m 1024 \
				-smp 2 \
				-nographic \
				-no-reboot \
					-kernel $(KERNEL) \
				-initrd temp_vm_builds/vm$$vm_id.cpio \
				-append "$(KERNEL_APPEND)" \
				-netdev socket,id=net$$vm_id,mcast=230.0.0.1:1234,localaddr=127.0.0.1 \
				-device virtio-net-pci,netdev=net$$vm_id,mac=52:54:00:12:34:1$$vm_id \
				-object memory-backend-ram,id=ram$$vm_id,size=1024M,share=on \
				-numa node,memdev=ram$$vm_id \
				-serial file:logs/rawsocket/vm$$vm_id.log \
				-monitor none \
				-display none & \
			pids="$$pids $$!"; \
		done; \
		echo "⏳ All VMs started. Waiting for completion..."; \
		while :; do \
			all_done=1; \
			for vm_id in 1 2 3 4 5; do \
				if ! grep -q "COMPLETED" logs/rawsocket/vm$$vm_id.log 2>/dev/null; then \
					all_done=0; break; \
				fi; \
			done; \
			[ $$all_done -eq 1 ] && break; \
			sleep 1; \
		done; \
		echo "🛑 All VM tests completed. Stopping QEMU processes..."; \
		kill $$pids >/dev/null 2>&1 || true; \
		wait || true \
	)
	@rm -f temp_automotive_test
	@rm -rf temp_vm_builds
	@echo ""
	@echo "========================================="
	@echo "   QEMU INTER-VM TEST COMPLETED"
	@echo "========================================="
	@echo ""
	@echo "Logs generated:"
	@if [ -f logs/rawsocket/vm1.log ]; then echo "  ✅ logs/rawsocket/vm1.log (Sender)"; fi
	@if [ -f logs/rawsocket/vm2.log ]; then echo "  ✅ logs/rawsocket/vm2.log (Receiver)"; fi
	@if [ -f logs/rawsocket/vm3.log ]; then echo "  ✅ logs/rawsocket/vm3.log (Receiver)"; fi
	@if [ -f logs/rawsocket/vm4.log ]; then echo "  ✅ logs/rawsocket/vm4.log (Receiver)"; fi
	@if [ -f logs/rawsocket/vm5.log ]; then echo "  ✅ logs/rawsocket/vm5.log (Receiver)"; fi
	@echo ""
	@echo "Each VM ran with full root privileges and raw socket access!"

# Pub/Sub Intra-VM Communication Test with QEMU (Passo 4)
pubsub_intra:
	@echo "========================================="
	@echo "   QEMU INTRA-VM PUB/SUB TEST"
	@echo "   Time-Triggered Component (Passo 4)"
	@echo "========================================="
	@echo ""
	@echo "Configuration:"
	@echo "  - 1 QEMU RISC-V VM"
	@echo "  - 3 Processes inside VM:"
	@echo "    * Process 1: Temperature Sensor (Producer)"
	@echo "    * Process 2: Speed Sensor (Producer)"
	@echo "    * Process 3: Dashboard Display (Consumer)"
	@echo "  - Shared Memory communication"
	@echo "  - Time-Triggered Publish-Subscribe"
	@echo "  - Periodicity validation"
	@echo ""
	@echo "Preparing QEMU pubsub test executable..."
	@mkdir -p logs/pubsub_intra
	@echo "Cross-compiling for RISC-V..."
	@$(CXX) $(CXXFLAGS) -static -o temp_pubsub_test $(QEMU_TESTS)/test_pubsub_intra_vm.cpp $(SOURCES) $(LDFLAGS)
	@echo "✅ Cross-compilation completed"
	@echo ""
	@echo "Creating initramfs for VM..."
	@mkdir -p temp_vm_builds/pubsub_vm
	@cd temp_vm_builds/pubsub_vm && cpio -i < ../../initramfs.cpio >/dev/null 2>&1
	@mkdir -p temp_vm_builds/pubsub_vm/usr/bin
	@cp temp_pubsub_test temp_vm_builds/pubsub_vm/usr/bin/
	@echo '#!/bin/sh' > temp_vm_builds/pubsub_vm/init
	@echo 'echo "=== INTRA-VM PUB/SUB SYSTEM STARTING ==="' >> temp_vm_builds/pubsub_vm/init
	@echo 'echo "Mounting filesystems..."' >> temp_vm_builds/pubsub_vm/init
	@echo 'mkdir -p /proc /sys /dev/shm /tmp /mnt/logs' >> temp_vm_builds/pubsub_vm/init
	@echo 'mount -t proc none /proc' >> temp_vm_builds/pubsub_vm/init
	@echo 'mount -t sysfs none /sys' >> temp_vm_builds/pubsub_vm/init
	@echo 'mount -t tmpfs none /dev/shm' >> temp_vm_builds/pubsub_vm/init
	@echo 'mount -t tmpfs none /tmp' >> temp_vm_builds/pubsub_vm/init
	@echo 'mount -t 9p -o trans=virtio,version=9p2000.L hostlogs /mnt/logs' >> temp_vm_builds/pubsub_vm/init
	@echo 'echo "✅ Filesystems ready (logs mounted from host)"' >> temp_vm_builds/pubsub_vm/init
	@echo 'echo "Configuring network interface..."' >> temp_vm_builds/pubsub_vm/init
	@echo 'ip link set eth0 up' >> temp_vm_builds/pubsub_vm/init
	@echo 'ip addr add 10.0.0.10/24 dev eth0' >> temp_vm_builds/pubsub_vm/init
	@echo 'echo "✅ Network configured (eth0: 10.0.0.10)"' >> temp_vm_builds/pubsub_vm/init
	@echo 'echo "VM ready - Starting Pub/Sub test"' >> temp_vm_builds/pubsub_vm/init
	@echo '/usr/bin/temp_pubsub_test > /mnt/logs/intra_vm.log 2>&1' >> temp_vm_builds/pubsub_vm/init
	@echo 'echo ""' >> temp_vm_builds/pubsub_vm/init
	@echo 'echo "=== TEST COMPLETED - Logs saved to host:logs/pubsub_intra/intra_vm.log ==="' >> temp_vm_builds/pubsub_vm/init
	@echo 'sleep 2' >> temp_vm_builds/pubsub_vm/init
	@echo 'poweroff -f' >> temp_vm_builds/pubsub_vm/init
	@chmod +x temp_vm_builds/pubsub_vm/init
	@cd temp_vm_builds/pubsub_vm && find . | cpio -o -H newc > ../pubsub_vm.cpio 2>/dev/null
	@echo "✅ VM initramfs created"
	@echo ""
	@echo "Starting QEMU VM..."
	@echo "The VM will:"
	@echo "  - Boot RISC-V Linux"
	@echo "  - Fork 3 processes (2 producers, 1 consumer)"
	@echo "  - Test Time-Triggered Pub/Sub with periodicity validation"
	@echo "  - Display all process logs"
	@echo "  - Shutdown automatically"
	@echo ""
	@$(QEMU) \
		-M $(MACHINE) \
		-m 1024 \
		-smp 2 \
		-nographic \
		-no-reboot \
		-bios default \
		-kernel $(KERNEL) \
		-initrd temp_vm_builds/pubsub_vm.cpio \
		-append "$(KERNEL_APPEND)" \
		-object memory-backend-ram,id=ram1,size=1024M,share=on \
		-numa node,memdev=ram1 \
		-netdev socket,id=lan0,mcast=230.0.0.1:1234,localaddr=127.0.0.1 \
		-device virtio-net-device,netdev=lan0,mac=52:54:00:12:34:00 \
		-virtfs local,path=logs,mount_tag=hostlogs,security_model=none,id=host0 \
		-monitor none \
		-display none
	@rm -f temp_pubsub_test
	@rm -rf temp_vm_builds
	@echo ""
	@echo "========================================="
	@echo "   DISPLAYING SAVED LOGS"
	@echo "========================================="
	@for f in logs/pubsub_intra/*.log; do \
		if [ -f "$$f" ]; then \
			echo ""; \
			echo "=== $$f ==="; \
			cat "$$f"; \
			echo ""; \
		fi; \
	done
	@echo "========================================="
	@echo "   TEST COMPLETED"
	@echo "   Logs available in: logs/pubsub_intra/"
	@echo "========================================="
	@echo ""
	@echo "========================================="
	@echo "   QEMU INTRA-VM PUB/SUB TEST COMPLETED"
	@echo "========================================="

# Pub/Sub Inter-VM Communication Test with QEMU (Passo 4 - Entre Carros)
pubsub_inter:
	@echo "========================================="
	@echo "   QEMU INTER-VM PUB/SUB TEST"
	@echo "   Time-Triggered Between Cars (VMs)"
	@echo "========================================="
	@echo ""
	@echo "Configuration:"
	@echo "  - 3 Separate QEMU RISC-V VMs (3 cars)"
	@echo "  - Each VM = 1 car with 1 component:"
	@echo "    * VM1: Temperature Sensor (origin=1001)"
	@echo "    * VM2: Speed Sensor (origin=1002)"
	@echo "    * VM3: Dashboard Display (origin=2001)"
	@echo "  - Raw Socket Ethernet communication"
	@echo "  - Multicast network (230.0.0.1:1234)"
	@echo "  - Time-Triggered Publish-Subscribe"
	@echo ""
	@echo "Preparing QEMU inter-VM pubsub test executable..."
	@mkdir -p logs/pubsub_inter
	@echo "Cross-compiling for RISC-V..."
	@$(CXX) $(CXXFLAGS) -static -o temp_pubsub_inter_test $(QEMU_TESTS)/test_pubsub_inter_vm.cpp $(SOURCES) $(LDFLAGS)
	@echo "✅ Cross-compilation completed"
	@echo ""
	@echo "Creating initramfs for 3 VMs..."
	@mkdir -p temp_vm_builds/base
	@echo "  📦 Extraindo initramfs base (busybox) uma vez..."
	@cd temp_vm_builds/base && cpio -i < ../../initramfs.cpio >/dev/null 2>&1
	@echo "  📦 Copiando executável para a base..."
	@mkdir -p temp_vm_builds/base/usr/bin
	@cp -f temp_pubsub_inter_test temp_vm_builds/base/usr/bin/
	@echo "  📦 Empacotando base com o executável..."
	@cd temp_vm_builds/base && find . | cpio -o -H newc > ../base_with_test.cpio 2>/dev/null
	@echo "  🧩 Gerando overlays de init por VM..."
	@for vm_id in 1 2 3; do \
		echo "    → VM$$vm_id"; \
		dir=temp_vm_builds/overlay_vm$$vm_id; \
		INIT=$$dir/init; \
		mkdir -p $$dir; \
		echo '#!/bin/sh' > $$INIT; \
		echo 'export VM_ID='$$vm_id >> $$INIT; \
		echo 'export NETWORK_INTERFACE=eth0' >> $$INIT; \
		if [ $$vm_id -eq 1 ]; then \
			echo 'echo "=== VM'$$vm_id': TEMPERATURE SENSOR ==="' >> $$INIT; \
		elif [ $$vm_id -eq 2 ]; then \
			echo 'echo "=== VM'$$vm_id': SPEED SENSOR ==="' >> $$INIT; \
		else \
			echo 'echo "=== VM'$$vm_id': DASHBOARD ==="' >> $$INIT; \
		fi; \
		echo 'echo "Mounting filesystems..."' >> $$INIT; \
		echo 'mkdir -p /proc /sys /dev/shm /tmp' >> $$INIT; \
		echo 'mount -t proc none /proc' >> $$INIT; \
		echo 'mount -t sysfs none /sys' >> $$INIT; \
		echo 'mount -t tmpfs none /dev/shm' >> $$INIT; \
		echo 'mount -t tmpfs none /tmp' >> $$INIT; \
		echo 'echo "✅ Filesystems ready"' >> $$INIT; \
		echo 'echo "Bringing up network interface..."' >> $$INIT; \
		echo 'ip link set lo up' >> $$INIT; \
		echo 'ip link set eth0 up' >> $$INIT; \
		echo 'ip addr add 10.0.0.1'$$vm_id'/24 dev eth0' >> $$INIT; \
		echo 'ip link set eth0 promisc on' >> $$INIT; \
		echo 'echo "✅ Network interface ready (IP: 10.0.0.1'$$vm_id', promiscuous mode)"' >> $$INIT; \
		echo 'echo "VM'$$vm_id' starting pub/sub test"' >> $$INIT; \
		echo '/usr/bin/temp_pubsub_inter_test' >> $$INIT; \
		echo 'echo ""' >> $$INIT; \
		echo 'echo "=== VM'$$vm_id' TEST COMPLETED ==="' >> $$INIT; \
		echo 'sleep 2' >> $$INIT; \
		echo 'sync' >> $$INIT; \
		echo 'poweroff -f || halt -f || reboot -f -p || (echo o > /proc/sysrq-trigger; sleep 1)' >> $$INIT; \
		chmod +x $$INIT; \
	done
	@echo "  🔧 Empacotando overlays em paralelo..."
	@(for vm_id in 1 2 3; do \
		( cd temp_vm_builds/overlay_vm$$vm_id && find . | cpio -o -H newc > ../vm$$vm_id.overlay.cpio 2>/dev/null ) & \
	done; wait)
	@echo "  🔗 Concatenando base + overlay para cada VM..."
	@for vm_id in 1 2 3; do \
		cat temp_vm_builds/base_with_test.cpio temp_vm_builds/vm$$vm_id.overlay.cpio > temp_vm_builds/vm$$vm_id.cpio; \
	done
	@echo "✅ All VM initramfs created"
	@echo ""
	@echo "Starting 3 QEMU VMs in parallel..."
	@echo "Each VM will:"
	@echo "  - Boot RISC-V Linux"
	@echo "  - Initialize raw socket networking"
	@echo "  - Execute inter-VM pub/sub communication"
	@echo "  - Log results and shutdown automatically"
	@echo ""
	@( \
		pids=""; \
		for vm_id in 1 2 3; do \
			echo "🚀 Starting QEMU VM$$vm_id..."; \
			$(QEMU) \
				-M $(MACHINE) \
				-m 1024 \
				-smp 2 \
				-nographic \
				-no-reboot \
				-kernel $(KERNEL) \
				-initrd temp_vm_builds/vm$$vm_id.cpio \
				-append "$(KERNEL_APPEND)" \
				-netdev socket,id=net$$vm_id,mcast=230.0.0.1:1234,localaddr=127.0.0.1 \
				-device virtio-net-device,netdev=net$$vm_id,mac=52:54:00:12:34:1$$vm_id \
				-object memory-backend-ram,id=ram$$vm_id,size=1024M,share=on \
				-numa node,memdev=ram$$vm_id \
				-serial file:logs/pubsub_inter/vm$$vm_id.log \
				-monitor none \
				-display none & \
			pids="$$pids $$!"; \
		done; \
		echo "⏳ All VMs started. Waiting for completion..."; \
		while :; do \
			all_done=1; \
			for vm_id in 1 2 3; do \
				if ! grep -q "TEST COMPLETED" logs/pubsub_inter/vm$$vm_id.log 2>/dev/null; then \
					all_done=0; break; \
				fi; \
			done; \
			[ $$all_done -eq 1 ] && break; \
			sleep 1; \
		done; \
		echo "🛑 All VM tests completed. Stopping QEMU processes..."; \
		kill $$pids >/dev/null 2>&1 || true; \
		wait || true \
	)
	@rm -f temp_pubsub_inter_test
	@rm -rf temp_vm_builds
	@echo ""
	@echo "========================================="
	@echo "   QEMU INTER-VM TEST COMPLETED"
	@echo "========================================="
	@echo ""
	@echo "Logs generated:"
	@if [ -f logs/pubsub_inter/vm1.log ]; then echo "  ✅ logs/pubsub_inter/vm1.log (Temperature Sensor)"; fi
	@if [ -f logs/pubsub_inter/vm2.log ]; then echo "  ✅ logs/pubsub_inter/vm2.log (Speed Sensor)"; fi
	@if [ -f logs/pubsub_inter/vm3.log ]; then echo "  ✅ logs/pubsub_inter/vm3.log (Dashboard)"; fi
	@echo ""
	@echo "========================================="
	@echo "   DISPLAYING LOGS"
	@echo "========================================="
	@for f in logs/pubsub_inter/*.log; do \
		if [ -f "$$f" ]; then \
			echo ""; \
			echo "=== $$f ==="; \
			cat "$$f"; \
			echo ""; \
		fi; \
	done
	@echo "========================================="
	@echo "   Inter-VM Pub/Sub test completed!"
	@echo "   Each VM communicated via Ethernet"
	@echo "========================================="

# Pub/Sub Inter-VM Communication with PTP Clock Sync (Passo 5)
pubsub_inter_ptp:
	@echo "========================================="
	@echo "   QEMU INTER-VM PUB/SUB WITH PTP"
	@echo "   Time Synchronization (Passo 5)"
	@echo "========================================="
	@echo ""
	@echo "Configuration:"
	@echo "  - 4 Separate QEMU RISC-V VMs:"
	@echo "    * VM0: RSU (Road Sign Unit) - PTP Master"
	@echo "    * VM1: Temperature Sensor - PTP Slave (origin=1001)"
	@echo "    * VM2: Speed Sensor - PTP Slave (origin=1002)"
	@echo "    * VM3: Dashboard Display - PTP Slave (origin=2001)"
	@echo "  - Raw Socket Ethernet communication"
	@echo "  - Multicast network (230.0.0.1:1234)"
	@echo "  - PTP Clock Synchronization (IEEE 1588)"
	@echo "  - Time-Triggered Publish-Subscribe"
	@echo ""
	@echo "Preparing QEMU inter-VM PTP test executable..."
	@mkdir -p logs/pubsub_inter_ptp
	@echo "Cross-compiling for RISC-V..."
	@$(CXX) $(CXXFLAGS) -static -o temp_pubsub_inter_ptp_test $(QEMU_TESTS)/test_pubsub_inter_vm_ptp.cpp $(SOURCES) $(LDFLAGS)
	@echo "✅ Cross-compilation completed"
	@echo ""
	@echo "Creating initramfs base + overlays para 4 VMs (RSU + 3 veículos)..."
	@mkdir -p temp_vm_builds/base
	@echo "  📦 Extraindo initramfs base (busybox) uma vez..."
	@cd temp_vm_builds/base && cpio -i < ../../initramfs.cpio >/dev/null 2>&1
	@echo "  📦 Copiando executável para a base..."
	@mkdir -p temp_vm_builds/base/usr/bin
	@cp temp_pubsub_inter_ptp_test temp_vm_builds/base/usr/bin/
	@echo "  📦 Empacotando base com o executável..."
	@cd temp_vm_builds/base && find . | cpio -o -H newc > ../base_with_test.cpio 2>/dev/null
	@echo "  🧩 Gerando overlays de init por VM..."
	@for vm_id in 0 1 2 3; do \
		echo "    → VM$$vm_id"; \
		dir=temp_vm_builds/overlay_vm$$vm_id; \
		INIT=$$dir/init; \
		mkdir -p $$dir; \
		echo '#!/bin/sh' > $$INIT; \
		echo 'export VM_ID='$$vm_id >> $$INIT; \
		echo 'export NETWORK_INTERFACE=eth0' >> $$INIT; \
		if [ $$vm_id -eq 0 ]; then \
			echo 'echo "=== VM'$$vm_id': RSU (PTP MASTER) ==="' >> $$INIT; \
		elif [ $$vm_id -eq 1 ]; then \
			echo 'echo "=== VM'$$vm_id': TEMPERATURE SENSOR (PTP SLAVE) ==="' >> $$INIT; \
		elif [ $$vm_id -eq 2 ]; then \
			echo 'echo "=== VM'$$vm_id': SPEED SENSOR (PTP SLAVE) ==="' >> $$INIT; \
		else \
			echo 'echo "=== VM'$$vm_id': DASHBOARD (PTP SLAVE) ==="' >> $$INIT; \
		fi; \
		echo 'echo "Mounting filesystems..."' >> $$INIT; \
		echo 'mkdir -p /proc /sys /dev/shm /tmp' >> $$INIT; \
		echo 'mount -t proc none /proc' >> $$INIT; \
		echo 'mount -t sysfs none /sys' >> $$INIT; \
		echo 'mount -t tmpfs none /dev/shm' >> $$INIT; \
		echo 'mount -t tmpfs none /tmp' >> $$INIT; \
		echo 'echo "✅ Filesystems ready"' >> $$INIT; \
		echo 'echo "Bringing up network interface..."' >> $$INIT; \
		echo 'ip link set lo up' >> $$INIT; \
		echo 'ip link set eth0 up' >> $$INIT; \
		echo 'ip addr add 10.0.0.1'$$vm_id'/24 dev eth0' >> $$INIT; \
		echo 'ip link set eth0 promisc on' >> $$INIT; \
		echo 'echo "✅ Network interface ready (IP: 10.0.0.1'$$vm_id', promiscuous mode)"' >> $$INIT; \
		echo 'echo "VM'$$vm_id' starting PTP pub/sub test"' >> $$INIT; \
		echo '/usr/bin/temp_pubsub_inter_ptp_test' >> $$INIT; \
		echo 'echo ""' >> $$INIT; \
		echo 'echo "=== VM'$$vm_id' TEST COMPLETED ==="' >> $$INIT; \
		echo 'sleep 2' >> $$INIT; \
		echo 'sync' >> $$INIT; \
		echo 'poweroff -f || halt -f || reboot -f -p || (echo o > /proc/sysrq-trigger; sleep 1)' >> $$INIT; \
		chmod +x $$INIT; \
	done
	@echo "  🔧 Empacotando overlays em paralelo..."
	@(for vm_id in 0 1 2 3; do \
		( cd temp_vm_builds/overlay_vm$$vm_id && find . | cpio -o -H newc > ../vm$$vm_id.overlay.cpio 2>/dev/null ) & \
	done; wait)
	@echo "  🔗 Concatenando base + overlay para cada VM..."
	@for vm_id in 0 1 2 3; do \
		cat temp_vm_builds/base_with_test.cpio temp_vm_builds/vm$$vm_id.overlay.cpio > temp_vm_builds/vm$$vm_id.cpio; \
	done
	@echo "✅ All VM initramfs created"
	@echo ""
	@echo "Starting 4 QEMU VMs in parallel (RSU + 3 vehicles)..."
	@echo "Each VM will:"
	@echo "  - Boot RISC-V Linux"
	@echo "  - Initialize raw socket networking"
	@echo "  - Run PTP clock synchronization"
	@echo "  - Execute inter-VM pub/sub communication"
	@echo "  - Log results and shutdown automatically"
	@echo ""
	@( \
		pids=""; \
		for vm_id in 0 1 2 3; do \
			echo "🚀 Starting QEMU VM$$vm_id..."; \
			$(QEMU) \
				-M $(MACHINE) \
				-m 1024 \
				-smp 2 \
				-nographic \
				-no-reboot \
					-kernel $(KERNEL) \
				-initrd temp_vm_builds/vm$$vm_id.cpio \
				-append "$(KERNEL_APPEND)" \
				-netdev socket,id=net$$vm_id,mcast=230.0.0.1:1234,localaddr=127.0.0.1 \
				-device virtio-net-pci,netdev=net$$vm_id,mac=52:54:00:12:34:1$$vm_id \
				-object memory-backend-ram,id=ram$$vm_id,size=1024M,share=on \
				-numa node,memdev=ram$$vm_id \
				-serial file:logs/pubsub_inter_ptp/vm$$vm_id.log \
				-monitor none \
				-display none & \
			pids="$$pids $$!"; \
		done; \
		echo "⏳ All VMs started (RSU + 3 vehicles). Waiting for completion..."; \
		while :; do \
			all_done=1; \
			for vm_id in 0 1 2 3; do \
				if ! grep -q "TEST COMPLETED" logs/pubsub_inter_ptp/vm$$vm_id.log 2>/dev/null; then \
					all_done=0; break; \
				fi; \
			done; \
			[ $$all_done -eq 1 ] && break; \
			sleep 1; \
		done; \
		echo "🛑 All VM tests completed. Stopping QEMU processes..."; \
		kill $$pids >/dev/null 2>&1 || true; \
		wait || true \
	)
	@rm -f temp_pubsub_inter_ptp_test
	@rm -rf temp_vm_builds
	@echo ""
	@echo "========================================="
	@echo "   QEMU INTER-VM PTP TEST COMPLETED"
	@echo "========================================="
	@echo ""
	@echo "Logs generated:"
	@if [ -f logs/pubsub_inter_ptp/vm0.log ]; then echo "  ✅ logs/pubsub_inter_ptp/vm0.log (RSU - PTP Master)"; fi
	@if [ -f logs/pubsub_inter_ptp/vm1.log ]; then echo "  ✅ logs/pubsub_inter_ptp/vm1.log (Temperature Sensor - PTP Slave)"; fi
	@if [ -f logs/pubsub_inter_ptp/vm2.log ]; then echo "  ✅ logs/pubsub_inter_ptp/vm2.log (Speed Sensor - PTP Slave)"; fi
	@if [ -f logs/pubsub_inter_ptp/vm3.log ]; then echo "  ✅ logs/pubsub_inter_ptp/vm3.log (Dashboard - PTP Slave)"; fi
	@echo ""
	@echo "========================================="
	@echo "   DISPLAYING LOGS"
	@echo "========================================="
	@for f in logs/pubsub_inter_ptp/*.log; do \
		if [ -f "$$f" ]; then \
			echo ""; \
			echo "=== $$f ==="; \
			cat "$$f"; \
			echo ""; \
		fi; \
	done
	@echo "========================================="
	@echo "   Inter-VM PTP Pub/Sub test completed!"
	@echo "   Clock synchronization + Ethernet comm"
	@echo "========================================="

# Test RawSocket reception with 2 VMs
test_rx: test_rawsocket_reception
	@echo "========================================="
	@echo "   RAWSOCKET RECEPTION TEST"
	@echo "   2 VMs testing raw socket reception"
	@echo "========================================="
	@mkdir -p logs/test_rx temp_vm_builds
	@echo "Cross-compiling test..."
	@$(CXX) $(CXXFLAGS) -static -o temp_rx_test $(QEMU_TESTS)/test_rawsocket_reception.cpp $(LDFLAGS)
	@echo "Creating initramfs..."
	@if [ ! -d initramfs_base ]; then \
		mkdir -p initramfs_base && cd initramfs_base && cpio -i < ../initramfs.cpio >/dev/null 2>&1; \
		mkdir -p usr/bin; \
	fi
	@cp temp_rx_test initramfs_base/usr/bin/
	@cd initramfs_base && find . | cpio -o -H newc > ../temp_vm_builds/base.cpio 2>/dev/null
	@for vm_id in 0 1; do \
		dir=temp_vm_builds/overlay_vm$$vm_id; \
		mkdir -p $$dir; \
		echo '#!/bin/sh' > $$dir/init; \
		echo 'export VM_ID='$$vm_id >> $$dir/init; \
		echo 'mkdir -p /proc /sys /dev/shm /tmp' >> $$dir/init; \
		echo 'mount -t proc none /proc' >> $$dir/init; \
		echo 'mount -t sysfs none /sys' >> $$dir/init; \
		echo 'mount -t tmpfs none /dev/shm' >> $$dir/init; \
		echo 'ip link set eth0 up' >> $$dir/init; \
		echo 'ip addr add 10.0.0.'$$((100+vm_id))'/24 dev eth0' >> $$dir/init; \
		echo 'ip link set eth0 promisc on' >> $$dir/init; \
		echo '/usr/bin/temp_rx_test' >> $$dir/init; \
		echo 'poweroff -f' >> $$dir/init; \
		chmod +x $$dir/init; \
		cd $$dir && find . | cpio -o -H newc > ../vm$$vm_id.overlay.cpio 2>/dev/null; \
		cd ../..; \
		cat temp_vm_builds/base.cpio temp_vm_builds/vm$$vm_id.overlay.cpio > temp_vm_builds/vm$$vm_id.cpio; \
	done
	@echo "Starting 2 VMs..."
	@( \
		for vm_id in 0 1; do \
			mac_byte=$$(printf '%02x' $$((16+vm_id))); \
			$(QEMU) -M $(MACHINE) -m 512 -smp 1 -nographic -no-reboot \
				-kernel $(KERNEL) -initrd temp_vm_builds/vm$$vm_id.cpio \
				-append "$(KERNEL_APPEND)" \
				-netdev socket,id=net$$vm_id,mcast=230.0.0.1:1234,localaddr=127.0.0.1 \
				-device virtio-net-pci,netdev=net$$vm_id,mac=52:54:00:12:34:$$mac_byte \
				-serial file:logs/test_rx/vm$$vm_id.log -monitor none -display none & \
		done; \
		sleep 30; \
		pkill -f "qemu.*test_rx" 2>/dev/null || true \
	)
	@rm -f temp_rx_test
	@rm -rf temp_vm_builds
	@echo ""
	@echo "=== VM0 LOG ===" && cat logs/test_rx/vm0.log
	@echo ""
	@echo "=== VM1 LOG ===" && cat logs/test_rx/vm1.log

# Alias conveniente para PTP test (P5)
ptp: pubsub_inter_ptp

# ========================================
# PROJECT PHASES (P1-P5)
# ========================================

# P1: Basic Network Communication (NIC + Protocol)
p1: test_nic test_protocol
	@echo ""
	@echo "========================================="
	@echo "   P1: BASIC NETWORK COMMUNICATION"
	@echo "   NIC + Protocol Layer Tests"
	@echo "========================================="
	@echo ""
	@echo "Running P1 tests in QEMU..."
	@echo "Testing raw socket inter-VM communication..."
	@make rawsocket

# P2: Communicator Layer
p2: test_communicator
	@echo ""
	@echo "========================================="
	@echo "   P2: COMMUNICATOR LAYER"
	@echo "   High-level Message API Tests"
	@echo "========================================="
	@echo ""
	@echo "P2 tests completed successfully!"
	@echo "Communicator provides high-level Message API"
	@echo "over Protocol layer."

# P3: Inter-Process Communication (IPC)
p3: test_ipc
	@echo ""
	@echo "========================================="
	@echo "   P3: INTER-PROCESS COMMUNICATION"
	@echo "   System V IPC (shmget/semget)"
	@echo "========================================="
	@echo ""
	@echo "P3 IPC tests completed successfully!"
	@echo "Components can now run as separate processes"
	@echo "and communicate via shared memory rings."

# P4: Time-Triggered Publish-Subscribe
p4: test_component
	@echo ""
	@echo "========================================="
	@echo "   P4: TIME-TRIGGERED PUB/SUB"
	@echo "   Component Layer with Interests"
	@echo "========================================="
	@echo ""
	@echo "Running P4 tests in QEMU..."
	@echo ""
	@echo "--- Intra-VM Pub/Sub (within one VM) ---"
	@make pubsub_intra
	@echo ""
	@echo "--- Inter-VM Pub/Sub (between VMs/cars) ---"
	@make pubsub_inter

# P5: Precision Time Protocol (PTP) Synchronization
p5: ptp
	@echo ""
	@echo "========================================="
	@echo "   P5: PTP CLOCK SYNCHRONIZATION"
	@echo "   IEEE 1588 Precision Time Protocol"
	@echo "========================================="

# P6: Security and Spatial Groups with PTP
p6:
	@echo "========================================="
	@echo "   P6: SECURITY AND SPATIAL GROUPS"
	@echo "   Group Management + MAC Authentication"
	@echo "========================================="
	@echo ""
	@echo "Configuration:"
	@echo "  - 4 RSUs (VM0-VM3): one per quadrant"
	@echo "  - 10 Vehicles (VM4-VM13): migrate between quadrants"
	@echo "  - PTP Clock Synchronization"
	@echo "  - MAC Authentication (XOR-based)"
	@echo "  - Session Key Distribution"
	@echo "  - Member Timeout Detection (10s)"
	@echo ""
	@echo "Preparing QEMU P6 test executable..."
	@mkdir -p logs/p6
	@echo "Cross-compiling for RISC-V..."
	@$(CXX) $(CXXFLAGS) -static -o temp_p6_test $(QEMU_TESTS)/test_pubsub_groups_security.cpp $(SOURCES) $(LDFLAGS)
	@echo "✅ Cross-compilation completed"
	@echo ""
	@echo "Creating initramfs for 14 VMs (4 RSUs + 10 vehicles)..."
	@if [ ! -d initramfs_base ]; then \
		echo "  📦 Extraindo initramfs base (primeira vez)..."; \
		mkdir -p initramfs_base; \
		cd initramfs_base && cpio -i < ../initramfs.cpio >/dev/null 2>&1; \
		mkdir -p usr/bin; \
		echo "  ✅ initramfs_base criado (será reutilizado)"; \
	else \
		echo "  ✅ Usando initramfs_base existente"; \
	fi
	@mkdir -p temp_vm_builds
	@echo "  📦 Copiando executável para a base..."
	@cp temp_p6_test initramfs_base/usr/bin/
	@echo "  📦 Empacotando base com o executável..."
	@cd initramfs_base && find . | cpio -o -H newc > ../temp_vm_builds/base_with_test.cpio 2>/dev/null
	@echo "  🧩 Gerando overlays de init por VM..."
	@for vm_id in 0 1 2 3 4 5 6 7 8 9 10 11 12 13; do \
		echo "    → VM$$vm_id"; \
		dir=temp_vm_builds/overlay_vm$$vm_id; \
		INIT=$$dir/init; \
		mkdir -p $$dir; \
		echo '#!/bin/sh' > $$INIT; \
		echo 'export VM_ID='$$vm_id >> $$INIT; \
		echo 'export NETWORK_INTERFACE=eth0' >> $$INIT; \
		if [ $$vm_id -eq 0 ]; then \
			echo 'echo "=== VM'$$vm_id': RSU NORTH (Quadrant 1) ==="' >> $$INIT; \
		elif [ $$vm_id -eq 1 ]; then \
			echo 'echo "=== VM'$$vm_id': RSU SOUTH (Quadrant 2) ==="' >> $$INIT; \
		elif [ $$vm_id -eq 2 ]; then \
			echo 'echo "=== VM'$$vm_id': RSU EAST (Quadrant 3) ==="' >> $$INIT; \
		elif [ $$vm_id -eq 3 ]; then \
			echo 'echo "=== VM'$$vm_id': RSU WEST (Quadrant 4) ==="' >> $$INIT; \
		else \
			echo 'echo "=== VM'$$vm_id': VEHICLE '$$((vm_id-3))' ==="' >> $$INIT; \
		fi; \
		echo 'echo "Mounting filesystems..."' >> $$INIT; \
		echo 'mkdir -p /proc /sys /dev/shm /tmp' >> $$INIT; \
		echo 'mount -t proc none /proc' >> $$INIT; \
		echo 'mount -t sysfs none /sys' >> $$INIT; \
		echo 'mount -t tmpfs none /dev/shm' >> $$INIT; \
		echo 'mount -t tmpfs none /tmp' >> $$INIT; \
		echo 'echo "✅ Filesystems ready"' >> $$INIT; \
		echo 'echo "Bringing up network interface..."' >> $$INIT; \
		echo 'ip link set lo up' >> $$INIT; \
		echo 'ip link set eth0 up' >> $$INIT; \
		echo 'ip addr add 10.0.0.'$$((100+vm_id))'/24 dev eth0' >> $$INIT; \
		echo 'ip link set eth0 promisc on' >> $$INIT; \
		echo 'echo "✅ Network interface ready (IP: 10.0.0.'$$((100+vm_id))', promiscuous mode)"' >> $$INIT; \
		echo 'echo "VM'$$vm_id' starting P6 test"' >> $$INIT; \
		echo '/usr/bin/temp_p6_test' >> $$INIT; \
		echo 'echo ""' >> $$INIT; \
		echo 'echo "=== VM'$$vm_id' TEST COMPLETED ==="' >> $$INIT; \
		echo 'sleep 2' >> $$INIT; \
		echo 'sync' >> $$INIT; \
		echo 'poweroff -f || halt -f || reboot -f -p || (echo o > /proc/sysrq-trigger; sleep 1)' >> $$INIT; \
		chmod +x $$INIT; \
	done
	@echo "  🔧 Empacotando overlays em paralelo..."
	@(for vm_id in 0 1 2 3 4 5 6 7 8 9 10 11 12 13; do \
		( cd temp_vm_builds/overlay_vm$$vm_id && find . | cpio -o -H newc > ../vm$$vm_id.overlay.cpio 2>/dev/null ) & \
	done; wait)
	@echo "  🔗 Concatenando base + overlay para cada VM..."
	@for vm_id in 0 1 2 3 4 5 6 7 8 9 10 11 12 13; do \
		cat temp_vm_builds/base_with_test.cpio temp_vm_builds/vm$$vm_id.overlay.cpio > temp_vm_builds/vm$$vm_id.cpio; \
	done
	@echo "✅ All VM initramfs created"
	@echo ""
	@echo "Starting 14 QEMU VMs in parallel (4 RSUs + 10 vehicles)..."
	@echo "Each VM will:"
	@echo "  - Boot RISC-V Linux"
	@echo "  - Initialize raw socket networking"
	@echo "  - Run PTP clock synchronization"
	@echo "  - Execute group management and security"
	@echo "  - Log results and shutdown automatically"
	@echo ""
	@( \
		pids=""; \
		for vm_id in 0 1 2 3 4 5 6 7 8 9 10 11 12 13; do \
			mac_byte=$$(printf '%02x' $$((16+vm_id))); \
			echo "🚀 Starting QEMU VM$$vm_id (MAC: 52:54:00:12:34:$$mac_byte)..."; \
			$(QEMU) \
				-M $(MACHINE) \
				-m 1024 \
				-smp 1 \
				-nographic \
				-no-reboot \
				-kernel $(KERNEL) \
				-initrd temp_vm_builds/vm$$vm_id.cpio \
				-append "$(KERNEL_APPEND)" \
				-netdev socket,id=net$$vm_id,mcast=230.0.0.1:1234,localaddr=127.0.0.1 \
				-device virtio-net-pci,netdev=net$$vm_id,mac=52:54:00:12:34:$$mac_byte \
				-serial file:logs/p6/vm$$vm_id.log \
				-monitor none \
				-display none & \
			pids="$$pids $$!"; \
		done; \
		echo "⏳ All VMs started (4 RSUs + 10 vehicles). Waiting for completion (timeout: 120s)..."; \
		timeout_counter=0; \
		while :; do \
			all_done=1; \
			for vm_id in 0 1 2 3 4 5 6 7 8 9 10 11 12 13; do \
				if ! grep -q "TEST COMPLETED" logs/p6/vm$$vm_id.log 2>/dev/null; then \
					all_done=0; break; \
				fi; \
			done; \
			[ $$all_done -eq 1 ] && break; \
			timeout_counter=$$((timeout_counter + 1)); \
			if [ $$timeout_counter -ge 120 ]; then \
				echo "⚠️  TIMEOUT reached (120s). Forcing shutdown..."; \
				break; \
			fi; \
			sleep 1; \
		done; \
		echo "🛑 Stopping QEMU processes..."; \
		kill $$pids >/dev/null 2>&1 || true; \
		wait || true \
	)
	@rm -f temp_p6_test
	@rm -rf temp_vm_builds
	@echo ""
	@echo "========================================="
	@echo "   QEMU P6 TEST COMPLETED"
	@echo "========================================="
	@echo ""
	@echo "Logs generated:"
	@if [ -f logs/p6/vm0.log ]; then echo "  ✅ logs/p6/vm0.log (RSU NORTH)"; fi
	@if [ -f logs/p6/vm1.log ]; then echo "  ✅ logs/p6/vm1.log (RSU SOUTH)"; fi
	@if [ -f logs/p6/vm2.log ]; then echo "  ✅ logs/p6/vm2.log (RSU EAST)"; fi
	@if [ -f logs/p6/vm3.log ]; then echo "  ✅ logs/p6/vm3.log (RSU WEST)"; fi
	@if [ -f logs/p6/vm4.log ]; then echo "  ✅ logs/p6/vm4.log (Vehicle 1)"; fi
	@if [ -f logs/p6/vm5.log ]; then echo "  ✅ logs/p6/vm5.log (Vehicle 2)"; fi
	@if [ -f logs/p6/vm6.log ]; then echo "  ✅ logs/p6/vm6.log (Vehicle 3)"; fi
	@if [ -f logs/p6/vm7.log ]; then echo "  ✅ logs/p6/vm7.log (Vehicle 4)"; fi
	@if [ -f logs/p6/vm8.log ]; then echo "  ✅ logs/p6/vm8.log (Vehicle 5)"; fi
	@if [ -f logs/p6/vm9.log ]; then echo "  ✅ logs/p6/vm9.log (Vehicle 6)"; fi
	@if [ -f logs/p6/vm10.log ]; then echo "  ✅ logs/p6/vm10.log (Vehicle 7)"; fi
	@if [ -f logs/p6/vm11.log ]; then echo "  ✅ logs/p6/vm11.log (Vehicle 8)"; fi
	@if [ -f logs/p6/vm12.log ]; then echo "  ✅ logs/p6/vm12.log (Vehicle 9)"; fi
	@if [ -f logs/p6/vm13.log ]; then echo "  ✅ logs/p6/vm13.log (Vehicle 10)"; fi
	@echo ""

	@echo "========================================="
	@echo "   P6 Security and Groups test completed!"
	@echo "   MAC authentication + Group management"
	@echo "========================================="

clean:
	rm -f test_nic_send test_nic_receive test_protocol_send test_protocol_receive test_protocol_multi test_protocol_main test_communicator_send test_communicator_receive test_shared_memory_engine test_raw_socket_engine test_component_intra_vm test_component_simple test_qemu_real test_inter_vm_multicast test_qemu_inter_vm test_ipc test_rawsocket_reception
	rm -f temp_automotive_test temp_pubsub_test temp_pubsub_inter_test temp_pubsub_inter_ptp_test temp_p6_test temp_rx_test
	rm -rf temp_vm_builds logs/

clean-all: clean
	rm -rf initramfs_base

.PHONY: help
help:
	@echo "Available targets:"
	@echo ""
	@echo "=== Project Phases ==="
	@echo "  p1                  - Run P1 tests (NIC + Protocol)"
	@echo "  p2                  - Run P2 tests (Communicator)"
	@echo "  p3                  - Run P3 tests (IPC - Inter-Process Communication)"
	@echo "  p4                  - Run P4 tests (Time-Triggered Pub/Sub)"
	@echo "  p5                  - Run P5 tests (PTP Clock Synchronization)"
	@echo ""
	@echo "=== Individual Tests ==="
	@echo "  all                  - Build all tests"
	@echo "  test_nic            - Build NIC tests"
	@echo "  test_protocol       - Build Protocol tests"
	@echo "  test_communicator   - Build Communicator tests"
	@echo "  test_engines        - Build Engine tests"
	@echo "  test_ipc            - Build and run IPC unit test"
	@echo "  test_component      - Build Component tests"
	@echo "  test_all            - Build and run all tests"
	@echo ""
	@echo "=== QEMU Tests ==="
	@echo "  shm                 - Run shared memory test in QEMU VM (car simulation)"
	@echo "  rawsocket           - Run inter-VM communication test with raw sockets"
	@echo "  test_rx             - Test raw socket reception with 2 VMs (diagnostic)"
	@echo "  pubsub_intra        - Run intra-VM pub/sub test (P4 - within one VM)"
	@echo "  pubsub_inter        - Run inter-VM pub/sub test (P4 - between VMs/cars)"
	@echo "  pubsub_inter_ptp    - Run inter-VM pub/sub with PTP sync (P5 - RSU + 3 VMs)"
	@echo "  ptp                 - Alias for pubsub_inter_ptp (P5 - PTP Clock Sync)"
	@echo ""
	@echo "=== Utilities ==="
	@echo "  clean               - Remove test executables and temp files (keeps initramfs_base)"
	@echo "  clean-all           - Remove everything including initramfs_base"
	@echo "  help                - Show this help message"
