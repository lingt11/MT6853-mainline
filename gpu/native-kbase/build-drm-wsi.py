"""Relink an already built Cannon Wayland PanVK with DRM-only discovery."""
import json, pathlib, shlex, subprocess, sys
P = pathlib.Path
build, src, out = [P(p).resolve() for p in sys.argv[1:]]
out.mkdir(exist_ok=True, parents=True)
target = 'src/panfrost/vulkan/libvulkan_panfrost.so'
c = src / 'src/panfrost/vulkan/panvk_instance.c'
data = c.read_text()
a = data.index('static VkResult\npanvk_enumerate_kbase(')
b = data.index('static VkResult\npanvk_physical_device_try_create(',a)
data = data[:a] + data[b:]
data = data.replace('#endif\n\nstatic void\npanvk_destroy_physical_device', 'static void\npanvk_destroy_physical_device')
a = data.index('   instance->vk.physical_devices.enumerate = panvk_enumerate_kbase;')
b = data.index('   instance->vk.physical_devices.destroy',a)
data = data[:a] + """   instance->vk.physical_devices.try_create_for_drm =
      panvk_physical_device_try_create;
""" + data[b:]
unit = build / 'cannon_drm_instance.c'
unit.write_text(data)
cmds = subprocess.check_output(['ninja','-t','commands',target],cwd=build,text=True).splitlines()
cc, = [shlex.split(x) for x in cmds if x.endswith('/panvk_instance.c')]
link = shlex.split(cmds[-1])
obj = cc[cc.index('-o')+1]
assert obj in link and link[link.index('-o')+1] == target
cc[-1] = str(unit)
cc = [x.replace(obj,'cannon_drm_instance.o') for x in cc]
subprocess.run(cc, cwd=build, check=True)
link[link.index(obj)] = 'cannon_drm_instance.o'
lib = out/'libvulkan_cannon_drm.so'
link[link.index('-o')+1] = str(lib)
subprocess.run(link,cwd=build,check=True)
(out/'cannon-drm.json').write_text(json.dumps({'file_format_version':'1.0.0','ICD':{'library_path':'./'+lib.name,'api_version':'1.0.0'}},indent=2)+'\n')
