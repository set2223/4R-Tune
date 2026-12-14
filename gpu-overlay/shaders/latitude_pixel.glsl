vec4 latitudePixel(vec3 color, float panelDistance) {
    float alpha = (220.0f / 255.0f) * clamp(179.0f / 255.0f - panelDistance, 0.0f, 1.0f);
    return vec4(color * alpha, alpha);
}
