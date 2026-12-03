#include "Core/UUID.h"
#include "Core/SecureRandom.h"

#include <array>
#include <mutex>
#include <random>

namespace Dark
{
    namespace
    {
        // Full-width seed: one 32-bit random_device draw gives only 2^32 streams.
        std::mt19937_64 makeGenerator()
        {
            std::array<uint32_t, 8> words{};
            if (!secureRandomBytes(words.data(), sizeof(words)))
            {
                std::random_device rd;
                for (uint32_t& w : words)
                    w = rd();
            }
            std::seed_seq seq(words.begin(), words.end());
            return std::mt19937_64(seq);
        }

        // Not for secrets: mt19937_64 output is predictable after enough samples.
        uint64_t nextId()
        {
            static std::mutex      mutex;
            static std::mt19937_64 gen = makeGenerator();
            std::lock_guard<std::mutex> lock(mutex);
            return gen();
        }
    } // namespace

    UUID::UUID()
    {
        uint64_t value = 0;
        if (!secureRandomBytes(&value, sizeof(value)) || value == 0)
            value = nextId();
        if (value == 0)
            value = 1;
        m_id = value;
    }

    UUID::UUID(uint64_t id) : m_id(id)
    {}

} // namespace Dark
