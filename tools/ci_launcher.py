import subprocess,sys
r=subprocess.run(sys.argv[1:],capture_output=True,text=True)
sys.stdout.write(r.stdout); sys.stderr.write(r.stderr)
if r.returncode:
 msg=(r.stderr or r.stdout).replace('\n',' | ')[:900]
 print(f"::error::compile FAILED {msg}",flush=True)
sys.exit(r.returncode)
