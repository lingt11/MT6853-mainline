/* SPDX-License-Identifier: MIT
 * Read-only ABI/property observations through a submit-disabled JM context.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>
#include "mali_kbase_ioctl.h"

/* Exact donor jm/mali_base_jm_kernel.h BASE_CONTEXT_SYSTEM_MONITOR_SUBMIT_DISABLED. */
#define SUBMIT_DISABLED (UINT32_C(1) << 1)
_Static_assert(BASE_UK_VERSION_MAJOR == 11 && BASE_UK_VERSION_MINOR == 31, "requires the pinned JM 11.31 UAPI");
_Static_assert(sizeof(struct kbase_ioctl_version_check) == 4, "unexpected VERSION ABI");
_Static_assert(sizeof(struct kbase_ioctl_set_flags) == 4, "unexpected SET_FLAGS ABI");
_Static_assert(sizeof(struct kbase_ioctl_get_gpuprops) == 16, "unexpected GPU props ABI");
_Static_assert(sizeof(struct kbase_ioctl_get_ddk_version) == 16, "unexpected DDK ABI");

static uint32_t le_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24;
}

static int gpu_id(const uint8_t *p, size_t n, uint32_t *id)
{
    int seen=0;
    while (n) {
        if (n<4) return 0;
        uint32_t key=le_u32(p);
        size_t count=(size_t)1<<(key&3U);
        p+=4; n-=4;
        if (n<count) return 0;
        if ((key>>2)==KBASE_GPUPROP_RAW_GPU_ID) {
            if (count!=4 || seen) return 0;
            *id=le_u32(p);
            seen=1;
        }
        p+=count; n-=count;
    }
    return seen;
}

static int failure(const char *stage, int ret)
{
    if (ret<0) fprintf(stderr,"%s: %s\n",stage,strerror(errno));
    else fprintf(stderr,"%s: unexpected result %d\n",stage,ret);
    return 1;
}

int main(void)
{
    static const char expected[]="K:r32p1-00bet5(GPL)";
    char version[128]={0};
    uint8_t props[4096];
    uint32_t id=0;
    struct stat st;
    struct kbase_ioctl_version_check abi={BASE_UK_VERSION_MAJOR,BASE_UK_VERSION_MINOR};
    struct kbase_ioctl_set_flags flags={.create_flags=SUBMIT_DISABLED};
    struct kbase_ioctl_get_ddk_version ddk={.version_buffer=(uintptr_t)version,.size=sizeof(version)};
    struct kbase_ioctl_get_gpuprops gp={0};
    int fd=open("/dev/mali0", O_RDWR|O_CLOEXEC|O_NOFOLLOW);
    int status=1, ret, wanted;
    if (fd<0) return failure("open /dev/mali0",fd);
    ret=fstat(fd,&st);
    if (ret<0 || !S_ISCHR(st.st_mode)) {failure("character node",ret); goto out;}
    ret=ioctl(fd,KBASE_IOCTL_VERSION_CHECK,&abi);
    if (ret!=0) {failure("JM VERSION_CHECK",ret); goto out;}
    if (abi.major!=11 || abi.minor!=31) {
        fprintf(stderr,"unexpected JM %u.%u (need 11.31)\n",(unsigned)abi.major,(unsigned)abi.minor);
        goto out;
    }
    ret=ioctl(fd,KBASE_IOCTL_SET_FLAGS,&flags);
    if (ret!=0) {failure("SET_FLAGS(submit disabled)",ret);goto out;}
    ret=ioctl(fd,KBASE_IOCTL_GET_DDK_VERSION,&ddk);
    if (ret!=(int)sizeof(expected) || memcmp(version,expected,sizeof(expected))) {
        failure("exact r32p1-00bet5 DDK version",ret);goto out;
    }
    wanted=ioctl(fd,KBASE_IOCTL_GET_GPUPROPS,&gp);
    if (wanted<=0 || (size_t)wanted>sizeof(props)) {failure("GET_GPUPROPS size",wanted);goto out;}
    gp.buffer=(uintptr_t)props; gp.size=(uint32_t)wanted;
    ret=ioctl(fd,KBASE_IOCTL_GET_GPUPROPS,&gp);
    if (ret!=wanted || !gpu_id(props,(size_t)wanted,&id)) {failure("GET_GPUPROPS data",ret);goto out;}
    /* Donor MT6853 G57 (TNAX): arch-major/product-major mask, not revision. */
    if ((id & UINT32_C(0xf00f0000)) != UINT32_C(0x90030000)) {
        fprintf(stderr,"unexpected MT6853 G57 raw GPU ID 0x%08" PRIx32 "\n",id);goto out;
    }
    status=0;
out:
    if (close(fd)<0) return failure("close JM context",-1);
    if (!status) printf("PASS: JM 11.31; %s; G57 raw GPU ID 0x%08" PRIx32 " (no jobs)\n",expected,id);
    return status;
}
