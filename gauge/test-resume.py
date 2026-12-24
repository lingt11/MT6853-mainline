"""Host test of the exact driver arithmetic, with no PMIC access."""
from pathlib import Path
import subprocess
import tempfile

src = Path(__file__).with_name("cannon_gauge.c").read_text()
body = src[src.index("static s64 car_delta"):src.index("static int snapshot_get")]
code = """
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
typedef int64_t s64;
typedef int32_t s32;
typedef uint32_t u32;
#define div_s64(x,y) ((x)/(y))
#define abs(x) llabs(x)
#define clamp_t(t,x,a,b) ((x)<(a)?(a):((x)>(b)?(b):(x)))
static int resume_count = 4, full_uah = 5000000;
static int resume_data[] = {2500000, 1000000, 5000000, 25};
static bool restored, counter_reset;
#define min_t(t,a,b) ((a)<(b)?(a):(b))
""" + body + """
int main(void) {
 assert(car_delta(-1,0)==0 && car_delta(0,-1)==0);
 assert(restore_charge(2300000,1001000,21000)==2500085 && restored);
 assert(restore_charge(2300000,999000,21000)==2499915);
 restored=false;
 resume_data[1]=20747325;
 assert(restore_charge(2300000,-27844,21000)==2497634 && counter_reset);
 restored=false;
 assert(restore_charge(2300000,-27844,61000)==2300000);
 assert(restore_charge(2300000,INT32_MIN,21000)==2300000);
 assert(restore_charge(1600000,1001000,21000)==1600000);
 resume_data[3]=181;
 assert(restore_charge(2300000,1001000,21000)==2300000);
 resume_data[3]=10; resume_data[2]=4000000;
 assert(restore_charge(2300000,1001000,21000)==2300000 && !restored);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "test"
    subprocess.run(["cc", "-x", "c", "-", "-fsanitize=undefined", "-o", exe],
                   input=code, text=True, check=True)
    subprocess.run([exe], check=True)
