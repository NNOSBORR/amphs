// Prelude em Lua puro (vector / color / math.*), roda em todo estado antes do script.
// Incluido DENTRO do namespace anonimo de engine.cpp. Dono: api de render/tipos.
// `register(vec_mt, col_mt)` guarda as metatables no registry (push_vector/push_color usam).

constexpr const char* k_prelude = R"LUA(
local register = ...
local sqrt, floor = math.sqrt, math.floor

local vec = {}
vec.__index = vec
vec.__name = "vector"
local function new_vec(x, y, z) return setmetatable({ x = x or 0, y = y or 0, z = z or 0 }, vec) end
vector = new_vec
vec.__add = function(a, b) return new_vec(a.x + b.x, a.y + b.y, a.z + b.z) end
vec.__sub = function(a, b) return new_vec(a.x - b.x, a.y - b.y, a.z - b.z) end
vec.__mul = function(a, b)
  if type(a) == "number" then return new_vec(b.x * a, b.y * a, b.z * a) end
  if type(b) == "number" then return new_vec(a.x * b, a.y * b, a.z * b) end
  return new_vec(a.x * b.x, a.y * b.y, a.z * b.z)
end
vec.__div = function(a, b)
  if type(b) == "number" then return new_vec(a.x / b, a.y / b, a.z / b) end
  return new_vec(a.x / b.x, a.y / b.y, a.z / b.z)
end
vec.__unm = function(a) return new_vec(-a.x, -a.y, -a.z) end
vec.__eq = function(a, b) return a.x == b.x and a.y == b.y and a.z == b.z end
vec.__tostring = function(a) return string.format("vector(%.2f, %.2f, %.2f)", a.x, a.y, a.z) end
function vec:length() return sqrt(self.x * self.x + self.y * self.y + self.z * self.z) end
function vec:length2d() return sqrt(self.x * self.x + self.y * self.y) end
function vec:dist(o) return (self - o):length() end
function vec:dist2d(o) return (self - o):length2d() end
function vec:dot(o) return self.x * o.x + self.y * o.y + self.z * o.z end
function vec:cross(o) return new_vec(self.y * o.z - self.z * o.y, self.z * o.x - self.x * o.z, self.x * o.y - self.y * o.x) end
function vec:normalized() local l = self:length(); if l == 0 then return new_vec() end return self / l end
function vec:lerp(o, t) return self + (o - self) * t end
function vec:clone() return new_vec(self.x, self.y, self.z) end
function vec:unpack() return self.x, self.y, self.z end
function vec:to_screen() return render.world_to_screen(self) end

local col = {}
col.__index = col
col.__name = "color"
local function clamp(v) v = floor((v or 255) + 0.5); if v < 0 then return 0 elseif v > 255 then return 255 end return v end
local function new_col(r, g, b, a)
  if type(r) == "string" then
    local h = r:gsub("#", "")
    local rr, gg, bb, aa = tonumber(h:sub(1, 2), 16), tonumber(h:sub(3, 4), 16), tonumber(h:sub(5, 6), 16), tonumber(h:sub(7, 8), 16)
    return setmetatable({ r = rr or 255, g = gg or 255, b = bb or 255, a = aa or 255 }, col)
  end
  if g == nil and b == nil and r ~= nil then return setmetatable({ r = clamp(r), g = clamp(r), b = clamp(r), a = 255 }, col) end
  return setmetatable({ r = clamp(r), g = clamp(g), b = clamp(b), a = clamp(a) }, col)
end
color = setmetatable({}, { __call = function(_, ...) return new_col(...) end })
col.__eq = function(a, b) return a.r == b.r and a.g == b.g and a.b == b.b and a.a == b.a end
col.__tostring = function(c) return string.format("color(%d, %d, %d, %d)", c.r, c.g, c.b, c.a) end
function col:alpha(a) return new_col(self.r, self.g, self.b, a) end
function col:alpha_mul(m) return new_col(self.r, self.g, self.b, self.a * m) end
function col:lerp(o, t) return new_col(self.r + (o.r - self.r) * t, self.g + (o.g - self.g) * t, self.b + (o.b - self.b) * t, self.a + (o.a - self.a) * t) end
function col:unpack() return self.r, self.g, self.b, self.a end
function col:to_hex() return string.format("#%02x%02x%02x%02x", self.r, self.g, self.b, self.a) end
function color.hsv(h, s, v, a)
  h = (h % 1) * 6; local i = floor(h); local f = h - i
  local p, q, t = v * (1 - s), v * (1 - s * f), v * (1 - s * (1 - f))
  local r, g, b
  if i == 0 then r, g, b = v, t, p elseif i == 1 then r, g, b = q, v, p elseif i == 2 then r, g, b = p, v, t
  elseif i == 3 then r, g, b = p, q, v elseif i == 4 then r, g, b = t, p, v else r, g, b = v, p, q end
  return new_col(r * 255, g * 255, b * 255, a or 255)
end

math.clamp = function(v, lo, hi) if v < lo then return lo elseif v > hi then return hi end return v end
math.lerp = function(a, b, t) return a + (b - a) * t end
math.round = function(v, d) local m = 10 ^ (d or 0); return floor(v * m + 0.5) / m end

register(vec, col)
)LUA";
