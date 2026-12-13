@echo off
rem Usage: clearance-sweep.cmd OUT_DIR, with HR_MAIN and HR_HEAD set to the two hyperroute executables.
rem OUT_DIR holds rs-740.dsn, rs-760.dsn, rs-780.dsn: tests/fixtures/rejected-seed.dsn with W's class clearance changed.
set T=%1
for %%c in (740 760 780) do (
  "%HR_MAIN%" --input %T%\rs-%%c.dsn --output %T%\main-%%c.ses --report %T%\main-%%c.json --edge-clearance-um 300 --grid-um 50 --max-iterations 1 --repair-rounds 0 --threads 1 --profile-endgame > %T%\main-%%c.log 2>&1
  "%HR_HEAD%" --input %T%\rs-%%c.dsn --output %T%\head-%%c.ses --report %T%\head-%%c.json --edge-clearance-um 300 --grid-um 50 --max-iterations 1 --repair-rounds 0 --threads 1 --profile-endgame > %T%\head-%%c.log 2>&1
)
