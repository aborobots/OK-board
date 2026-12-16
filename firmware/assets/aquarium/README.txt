Aquarium background v1
23.0.2 adds storybook-reef-v1.png, zen-ink-garden-v1.png, moonlit-grotto-v1.png and neon-aquarium-v1.png.
They were made with built-in image generation on 2026-11-29. Final prompts: THEMES-23.0.2-PROMPTS.txt.
All four previous background assets and their order are preserved; these new themes append as choices 5-8.
23.0.1 adds sunny-shallows-v1.png, coral-bay-v1.png, and white-sand-garden-v1.png.
All three were generated with the built-in image generation tool on 2026-11-29.
See THEMES-PROMPTS.txt for the complete final prompts. The old background is theme 4.
tools/pack_aquarium_themes.py only resizes and RGB565-encodes these originals.
Created using the built-in image generation tool for this project's aquarium variant.
The original generated image is preserved as aquarium-background-v1.png.
pack_aquarium_art.py performs only fixed-size raster resampling and RGB565 encoding for the 560 x 170 firmware framebuffer; it does not redesign the image.
Fish, food, bubbles, caustic motion, hiding, growth and interface are drawn at runtime by the firmware.

Final generation prompt:
Use case: stylized-concept. Asset type: background-only panorama for a small embedded virtual aquarium game (screen 560 by 170). Primary request: an exquisitely crafted cozy freshwater planted aquarium, viewed straight-on from inside the glass, no aquarium border and no outside room. Style: high-end hand-painted 2D game background, charming and softly luminous, richly detailed but clean readable silhouettes when downscaled. Very wide panoramic 3:1 composition. Clear dark teal blue water occupying the middle two thirds with plenty of empty swimming room. Slender feathery aquatic plants, broad curling leaves, mossy rounded slate stones and tiny warm red aquatic plants clustered at the far left and far right edges. One small dark grotto in the rocks at each lower corner for fish to hide in. Low golden sand bed only the bottom 12 percent. Gentle warm-white light shafts and subtle shimmering turquoise caustics coming from the top; depth and tranquility. The upper 15 percent should remain mostly empty dark water for a UI overlay. Important: absolutely NO fish, NO animals, NO bubbles (these will be animated by code), NO text, NO UI, NO letters, NO logos, no border. Not a screenshot or device mockup. Render one seamless complete background image, landscape.
