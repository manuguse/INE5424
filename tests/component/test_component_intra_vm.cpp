#include <iostream>
#include <chrono>
#include <thread>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#include <cmath>
#include <sys/mman.h>
#include <semaphore.h>
#include "../../includes/component.h"
#include "../../includes/shared_memory_engine.h"
#include "../../includes/nic.h"
#include "../../includes/protocol.h"
#include "../../includes/engines.h"

// Type aliases for intra-VM testing
using TestNIC = NIC<MockRawEngine, SharedMemoryEngine>;
using TestProtocol = Protocol<TestNIC>;
using TestComponent = Component<TestProtocol>;

void cleanup_shared_resources()
{
    // Cleanup shared memory and semaphores
    shm_unlink("/automotive_vm_shm");
    sem_unlink("/automotive_vm_sem");
}

// Helper para obter timestamp em microsegundos
uint64_t get_timestamp_us()
{
    auto now = std::chrono::system_clock::now();
    auto duration = now.time_since_epoch();
    return std::chrono::duration_cast<std::chrono::microseconds>(duration).count();
}

// Simula um sensor de temperatura (produtor)
void temperature_sensor_process()
{
    std::cout << "=== TEMPERATURE SENSOR (Producer) ===\n";

    // Give parent time to initialize first
    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    // Setup sensor component
    TestNIC::Address sensor_mac;
    sensor_mac.bytes = {0xAA, 0xBB, 0xCC, 0xDD, 0x00, 0x01};
    TestProtocol::Address sensor_addr(sensor_mac, 1);

    // NIC initialization is handled by Protocol singleton
    TestComponent sensor(&TestProtocol::instance(), sensor_addr, 1001);
    std::cout << "✅ Temperature sensor component ready (origin: 1001)\n";

    // Declarar que pode produzir temperatura
    sensor.can_produce(DataType::TEMPERATURE, [](uint8_t* value_out, uint16_t& size_out) {
        // Simular leitura de temperatura (25.5°C)
        float temp = 25.5f + (rand() % 10) / 10.0f;  // 25.5 - 26.4°C
        std::memcpy(value_out, &temp, sizeof(float));
        size_out = sizeof(float);

        std::cout << "🌡️  Sensor producing: " << temp << "°C\n";
    });

    std::cout << "✅ Sensor registered TEMPERATURE producer\n";

    // Aguardar por interesses e enviar respostas periódicas
    // As threads internas do Component cuidam disso automaticamente
    std::cout << "🔄 Sensor waiting for interests...\n";

    // Ficar ativo por 15 segundos
    std::this_thread::sleep_for(std::chrono::seconds(15));

    std::cout << "🏁 Sensor process finished\n";
}

// Simula um display que consome temperatura (consumidor)
void display_process()
{
    std::cout << "=== DISPLAY (Consumer) ===\n";

    // Setup display component
    TestNIC::Address display_mac;
    display_mac.bytes = {0xAA, 0xBB, 0xCC, 0xDD, 0x00, 0x02};
    TestProtocol::Address display_addr(display_mac, 2);

    // NIC initialization is handled by Protocol singleton
    TestComponent display(&TestProtocol::instance(), display_addr, 2001);
    std::cout << "✅ Display component ready (origin: 2001)\n";

    // Give sensor time to start
    std::this_thread::sleep_for(std::chrono::seconds(2));

    // Declarar interesse em temperatura
    // Período de 2ms (intra-VM típico)
    uint64_t now = get_timestamp_us();
    uint64_t TI = now + 1000000;  // Começar em 1 segundo
    uint64_t TF = now + 12000000; // Terminar em 12 segundos

    std::cout << "📢 Display declaring interest in TEMPERATURE (period=2ms, duration=11s)\n";
    display.declare_interest(DataType::TEMPERATURE, Period::INTRA_VM_2MS, TI, TF);

    // Receber respostas e validar periodicidade
    std::cout << "\n--- RECEIVING TEMPERATURE RESPONSES ---\n";

    std::vector<uint64_t> response_timestamps;
    auto start_time = std::chrono::steady_clock::now();
    int received_count = 0;

    // Aguardar até que estejamos dentro da janela TI-TF
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));

    while (std::chrono::steady_clock::now() - start_time < std::chrono::seconds(13)) {
        ResponseMessage response;

        if (display.receive_response(&response)) {
            if (response.type == DataType::TEMPERATURE) {
                received_count++;
                response_timestamps.push_back(response.timestamp);

                // Extrair temperatura
                float temp = 0.0f;
                if (response.value_size >= sizeof(float)) {
                    std::memcpy(&temp, response.value, sizeof(float));
                }

                std::cout << "📊 [" << received_count << "] Received TEMPERATURE: "
                          << temp << "°C (origin: " << response.origin
                          << ", ts: " << response.timestamp << ")\n";
            }
        }
    }

    // Análise de periodicidade
    std::cout << "\n========================================\n";
    std::cout << "       PERIODICITY ANALYSIS\n";
    std::cout << "========================================\n";
    std::cout << "Total responses received: " << received_count << "\n";

    if (response_timestamps.size() >= 2) {
        // Calcular intervalos entre respostas
        std::vector<uint64_t> intervals;
        for (size_t i = 1; i < response_timestamps.size(); i++) {
            intervals.push_back(response_timestamps[i] - response_timestamps[i-1]);
        }

        // Calcular estatísticas
        uint64_t sum = 0;
        uint64_t min_interval = intervals[0];
        uint64_t max_interval = intervals[0];

        for (uint64_t interval : intervals) {
            sum += interval;
            if (interval < min_interval) min_interval = interval;
            if (interval > max_interval) max_interval = interval;
        }

        double avg_interval = static_cast<double>(sum) / intervals.size();

        // Calcular desvio padrão
        double variance = 0.0;
        for (uint64_t interval : intervals) {
            double diff = interval - avg_interval;
            variance += diff * diff;
        }
        double std_dev = std::sqrt(variance / intervals.size());

        std::cout << "Expected period: 2000 us (2ms)\n";
        std::cout << "Average interval: " << avg_interval << " us\n";
        std::cout << "Min interval: " << min_interval << " us\n";
        std::cout << "Max interval: " << max_interval << " us\n";
        std::cout << "Std deviation: " << std_dev << " us\n";

        // Validação: média deve estar próxima de 2000us (±20%)
        double expected = 2000.0;
        double tolerance = expected * 0.20;  // 20% tolerance

        if (std::abs(avg_interval - expected) <= tolerance) {
            std::cout << "✅ PASS: Periodicity within tolerance\n";
        } else {
            std::cout << "❌ FAIL: Periodicity outside tolerance\n";
        }
    } else {
        std::cout << "⚠️  Not enough responses to analyze periodicity\n";
    }

    TestNIC::close();
    std::cout << "🏁 Display process finished\n";
}

int main()
{
    std::cout << "========================================\n";
    std::cout << "   COMPONENT INTRA-VM TEST\n";
    std::cout << "   Time-Triggered Pub/Sub (Shared Memory)\n";
    std::cout << "========================================\n\n";

    // Cleanup any existing shared resources
    cleanup_shared_resources();

    // Seed random for temperature variations
    srand(time(nullptr));

    pid_t pid = fork();

    if (pid == 0) {
        // Child process: Temperature Sensor (Producer)
        temperature_sensor_process();
        exit(0);
    } else if (pid > 0) {
        // Parent process: Display (Consumer)
        display_process();

        // Wait for child to finish
        int status;
        waitpid(pid, &status, 0);

        std::cout << "\n========================================\n";
        std::cout << "           TEST COMPLETED\n";
        std::cout << "========================================\n";

        // Cleanup shared resources
        cleanup_shared_resources();
    } else {
        perror("fork failed");
        cleanup_shared_resources();
        return 1;
    }

    return 0;
}
