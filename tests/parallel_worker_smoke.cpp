#include "internal/parallel_decoder.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

double percentile(std::vector<double>& values, double share) {
    std::sort(values.begin(),values.end());
    return values[static_cast<std::size_t>(share*values.size())-1];
}

} // namespace

int main() {
    try {
        using miraOCR::detail::ParallelDecoderPool;
        {
            ParallelDecoderPool pool(1);
            std::vector<int> executed;
            std::mutex guard;
            std::vector<std::future<int>> results;
            for (int i=0;i<32;++i) {
                results.push_back(pool.submit([i,&executed,&guard] {
                    std::lock_guard<std::mutex> lock(guard);
                    executed.push_back(i);
                    return i*3;
                }));
            }
            for (int i=0;i<32;++i) require(results[static_cast<std::size_t>(i)].get()==i*3,
                                             "Risultato FIFO errato");
            for (int i=0;i<32;++i) require(executed[static_cast<std::size_t>(i)]==i,
                                             "Coda FIFO fuori ordine");
        }
        {
            ParallelDecoderPool pool(2);
            std::atomic<int> completed{0};
            std::atomic<bool> failed{false};
            std::vector<std::thread> submitters;
            for (int t=0;t<4;++t) {
                submitters.emplace_back([t,&pool,&completed,&failed] {
                    std::vector<std::future<int>> results;
                    for (int i=0;i<64;++i)
                        results.push_back(pool.submit([t,i,&completed] {
                            completed.fetch_add(1,std::memory_order_relaxed);
                            return t*1000+i;
                        }));
                    for (int i=0;i<64;++i)
                        if (results[static_cast<std::size_t>(i)].get()!=t*1000+i)
                            failed.store(true,std::memory_order_relaxed);
                });
            }
            for (auto& thread : submitters) thread.join();
            require(!failed.load() && completed.load()==256,
                    "Job perduti o risultati errati con quattro submitter");
            auto bad=pool.submit([]() -> int { throw std::runtime_error("errore QR sintetico"); });
            bool propagated=false;
            try { (void)bad.get(); }
            catch (const std::runtime_error& e) { propagated=std::string(e.what())=="errore QR sintetico"; }
            require(propagated,"Eccezione non propagata dal future");
            require(pool.submit([] { return 73; }).get()==73,
                    "Worker terminato dopo un'eccezione del job");

            std::vector<std::uint8_t> borrowed(4096,7);
            std::atomic<int> running{0};
            auto borrowed_job=pool.submit([pixel=borrowed.data(),&running] {
                running.fetch_add(1);
                int sum=0;
                for (int i=0;i<4096;++i) sum+=pixel[i];
                running.fetch_sub(1);
                return sum;
            });
            try { throw std::runtime_error("errore nella fase lineare"); }
            catch (const std::runtime_error&) { borrowed_job.wait(); }
            require(running.load()==0 && borrowed_job.get()==4096*7,
                    "Buffer Frame preso in prestito oltre la durata del caller");
            borrowed.clear();

            constexpr int warmup=1000, rounds=10000;
            volatile std::uint64_t checksum=0;
            for (int i=0;i<warmup;++i) checksum+=pool.submit([i] { return i; }).get();
            std::vector<double> timings;
            timings.reserve(rounds);
            for (int i=0;i<rounds;++i) {
                const auto started=std::chrono::steady_clock::now();
                checksum+=pool.submit([i] { return i+1; }).get();
                const auto ended=std::chrono::steady_clock::now();
                timings.push_back(std::chrono::duration<double,std::micro>(ended-started).count());
            }
            const double p50=percentile(timings,0.50), p95=percentile(timings,0.95);
            std::cout << "OK ParallelDecoderPool: FIFO, 4 submitter/256 job, exceptions, "
                         "buffer borrowed e wait nel catch; job vuoto submit+get "
                      << "p50=" << p50 << "us p95=" << p95 << "us checksum=" << checksum << '\n';
        }
        {
            std::future<int> drained;
            {
                ParallelDecoderPool pool(1);
                drained=pool.submit([] {
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                    return 99;
                });
            }
            require(drained.get()==99,"Destructor ha perso un job in coda");
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL ParallelDecoderPool: " << e.what() << '\n';
        return 1;
    }
}
