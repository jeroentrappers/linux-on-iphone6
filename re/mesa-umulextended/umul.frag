#version 450
flat in uint id;
out uvec2 o;
void main() {
  uint hi, lo;
  umulExtended((id + 13u) * 0x9e3779b9u, 0x85ebca6bu, hi, lo);
  o = uvec2(hi, lo);
}
