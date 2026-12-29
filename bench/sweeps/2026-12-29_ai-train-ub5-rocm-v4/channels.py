"""Fresh channel pretraining only. No previous routing data or checkpoints."""

from concurrent.futures import ThreadPoolExecutor

from ai_route_trace import digest
from intake import HOME, authorize, exclusions, save
from routes import design, run

if __name__ == "__main__":
    authorize()
    assert not (HOME / "opening.json").exists()
    jobs = {
        digest(design(n, i)[1].encode()): ("synthetic", n, i)
        for n in (6, 8, 10, 12, 14)
        for i in range(22501, 22521)
    }
    assert set(jobs).isdisjoint(exclusions()[0])
    with ThreadPoolExecutor(3) as pool:
        rows = [r for r in pool.map(run, jobs.values()) if r]
    assert 0 < len(rows) <= 100
    save(HOME / "graphs/synthetic.json", rows)
