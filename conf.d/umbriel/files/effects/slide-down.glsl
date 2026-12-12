// Slide the scratchpad window down from the top edge on show and back up on hide,
// while leaving the full-output dim backdrop stationary (it already fades via its alpha).
// The compositor supplies main(), precision, uniforms, and umbriel_sample().
vec4 animation(vec2 uv) {
  // Umbriel binds animation.scratchpad.effect to both the scratchpad window and the
  // solid-black dim backdrop rect. Pass the uniform black backdrop through untouched.
  vec4 c0 = umbriel_sample(vec2(0.001, 0.001));
  vec4 c1 = umbriel_sample(vec2(0.999, 0.999));
  vec4 cm = umbriel_sample(vec2(0.5, 0.5));
  bool is_dim = c0.a > 0.0 && c1.a > 0.0
    && dot(c0.rgb, vec3(1.0)) < 0.002
    && dot(c1.rgb, vec3(1.0)) < 0.002
    && dot(cm.rgb, vec3(1.0)) < 0.002
    && abs(c0.a - cm.a) < 0.01;
  if (is_dim) {
    return umbriel_sample(uv);
  }

  float t = umbriel_direction > 0.0 ? umbriel_clamped_progress : 1.0 - umbriel_clamped_progress;
  if (t <= 0.0) return vec4(0.0);
  vec2 sample_uv = vec2(uv.x, uv.y + (1.0 - t));
  float fade = smoothstep(0.0, 0.15, t);
  return umbriel_sample(sample_uv) * fade;
}
