#include "host.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Stands in for the game that examples/externals.jz belongs to */

typedef struct
{
  int32_t width;
  int32_t height;
} host_texture;

static bool
host_play_sound(jz_script* script,
                const jz_value* args,
                size_t arg_count,
                jz_value* result,
                void* user)
{
  (void)script;
  (void)result;
  (void)user;
  const char* name;
  return arg_count == 1 && jz_get_string(args[0], &name, NULL)
      && printf("♪ %s\n", name) > 0;
}

static bool
host_load_texture(jz_script* script,
                  const jz_value* args,
                  size_t arg_count,
                  jz_value* result,
                  void* user)
{
  (void)args;
  (void)arg_count;
  (void)user;
  host_texture* texture = malloc(sizeof(*texture));
  if (!texture) {
    return false;
  }

  *texture = (host_texture){.width = 64, .height = 32};
  if (!jz_new_handle(script, jz_id_of("Texture"), texture, free, result)) {
    free(texture);
    return false;
  }

  return true;
}

/* `user` is the offset of the number in the texture */
static bool
host_texture_size(jz_script* script,
                  const jz_value* args,
                  size_t arg_count,
                  jz_value* result,
                  void* user)
{
  (void)script;
  void* texture;
  if (arg_count != 1
      || !jz_get_handle(args[0], jz_id_of("Texture"), &texture)) {
    return false;
  }

  const size_t* offset = user;
  *result = jz_int(*(const int32_t*)((const char*)texture + *offset));
  return true;
}

/* Only the first entity has a component, which is its health */
static bool
host_get_component(jz_script* script,
                   const jz_value* args,
                   size_t arg_count,
                   jz_value* result,
                   void* user)
{
  (void)user;
  int32_t entity;
  jz_name type;
  if (arg_count != 1 || !jz_get_int(args[0], &entity)
      || !jz_script_type_arg(script, 0, &type)) {
    return false;
  }

  if (entity != 1 || strcmp(type.text, "Health") != 0) {
    return true;
  }

  return jz_new_struct(script, type.id, result)
      && jz_set_field(result, jz_id_of("hp"), jz_int(80));
}

bool
jazz_register_host(jz_vm* vm)
{
  static size_t width = offsetof(host_texture, width);
  static size_t height = offsetof(host_texture, height);
  return jazz_register_raylib(vm)
      && jz_vm_register(vm, "playSound", "(string)", host_play_sound, NULL,
                        NULL)
      && jz_vm_register(vm, "loadTexture", "(string) -> Texture",
                        host_load_texture, NULL, NULL)
      && jz_vm_register(vm, "Texture.width", "(Texture) -> int",
                        host_texture_size, &width, NULL)
      && jz_vm_register(vm, "Texture.height", "(Texture) -> int",
                        host_texture_size, &height, NULL)
      && jz_vm_register(vm, "getComponent", "(int) -> ?_", host_get_component,
                        NULL, NULL);
}
