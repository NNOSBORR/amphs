#pragma once

// Texto da aba "api" do editor (lua::api_reference). Manter em sincronia com
// docs/amphs.d.lua e a pagina /lua do site.

namespace lua::detail {

	inline constexpr const char* k_api_reference =
R"(-- amphs lua api (Lua 5.4, sandbox)
-- callbacks
callbacks.add(name, fn) / callbacks.remove(name, fn)
  "paint"          fn()            desenhar (render.*)
  "create_move"    fn(cmd)         a cada comando
  "frame_stage"    fn(stage)
  "level_init"     fn(map_name)
  "level_shutdown" fn()
  "unload"         fn()
  eventos: player_death player_hurt player_spawn round_start round_end
           round_freeze_end bullet_impact weapon_fire bomb_planted
           bomb_defused bomb_exploded begin_new_match item_purchase
           player_footstep vote_cast      fn(e)
     e:get_int(k)  e:get_float(k)  e:get_bool(k)  e:get_player(k) -> player
-- render (so dentro de "paint")
render.line(x1,y1,x2,y2,col[,thick])
render.rect(x,y,w,h,col[,round[,thick]])   render.rect_filled(x,y,w,h,col[,round])
render.gradient(x,y,w,h,col_l,col_r[,col_br,col_bl[,round]])
render.circle(x,y,r,col[,thick])  render.circle_filled(x,y,r,col)
render.triangle(x1,y1,x2,y2,x3,y3,col)  render.polyline({x,y,...},col[,thick[,closed]])
render.text(x,y,text,col[,flags])  flags: c C r o s b + - p
render.measure_text(text[,flags]) -> w,h
render.blur(x,y,w,h[,round])  render.push_clip(x,y,w,h)  render.pop_clip()
render.screen_size() -> w,h   render.world_to_screen(vec) -> x,y | nil
-- imagens (png jpg gif bmp na pasta lua\images; gif anima sozinho)
render.load_image(file) -> img | nil,err      (pode no topo do script; max 32)
render.image(img,x,y[,w,h[,col[,round]]])      render.image_uv(img,x,y,w,h,u0,v0,u1,v1[,col])
img:size() -> w,h  img:frames()  img:frame()  img:set_frame(i)  img:reset()  img:set_speed(x)
-- tipos
vector(x,y,z)  :length() :length2d() :dist(v) :dot(v) :cross(v) :normalized() :to_screen()
color(r,g,b[,a]) | color("#ff00aa")  :alpha(a) :lerp(c,t) :to_hex()   color.hsv(h,s,v[,a])
-- ui (criar no topo do script; aparece em Lua > my scripts)
ui.checkbox(name[,default])  ui.slider(name,min,max[,default[,fmt]])
ui.combo(name,{items}[,default])  ui.color(name[,color])  ui.button(name,fn)
ui.input(name[,text])  ui.label(text[,color])
  el:get()  el:set(v)  el:set_visible(bool)       (combo:get() -> index, name)
  el:popup(function() ... end)   capsula de opcoes ao lado de el (1 nivel)
    local box = ui.checkbox("box", true)
    box:popup(function() box_col = ui.color("color") end)
-- entity
entity.get_local() -> player|nil   entity.get_players([enemies_only]) -> {player}
player:get_name() :get_health() :get_armor() :get_team() :get_money() :get_ping()
      :is_alive() :is_enemy() :is_local() :is_scoped() :get_weapon()
      :get_origin() :get_eye_pos() :get_velocity() :get_bbox() -> x1,y1,x2,y2|nil
      :get_index() :get_steamid()
-- cmd (create_move)
cmd:get_buttons()  cmd:has_button(IN_JUMP)  cmd:get_move() -> fwd,side
cmd:set_move(fwd,side)  cmd:get_viewangles() -> vector   cmd.command_number
IN_ATTACK IN_JUMP IN_DUCK IN_FORWARD IN_BACK IN_USE IN_MOVELEFT IN_MOVERIGHT
IN_ATTACK2 IN_RELOAD IN_SPEED
-- engine / globals / input / client
engine.exec(cmd)  engine.is_in_game()  engine.get_map_name()
globals.curtime()  globals.tickcount()  globals.realtime()  globals.frametime()
input.is_key_down(vk|"A")  input.is_key_pressed(vk)  input.mouse_pos()  input.is_menu_open()
client.username()  client.time()  client.fps()
json.encode(t[,pretty])  json.decode(s)
print(...)  print_error(...)  script.name  script.unload()
math.clamp(v,lo,hi) math.lerp(a,b,t) math.round(v[,decimals])
)";

} // namespace lua::detail
