import subprocess,sys
print("::error::compile "+" ".join(sys.argv[1:])[:300],flush=True)
r=subprocess.run(sys.argv[1:])
if r.returncode: print(f"::error::compile FAILED rc={r.returncode} "+" ".join(sys.argv[1:])[:300],flush=True)
sys.exit(r.returncode)
