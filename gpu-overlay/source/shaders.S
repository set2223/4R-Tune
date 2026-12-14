.section .rodata.stage1_shaders, "a", %progbits
.balign 4
.global stage1_panel_vert
.global stage1_panel_vert_end
stage1_panel_vert:
.incbin "panel.vert.dksh"
stage1_panel_vert_end:
.balign 4
.global stage1_panel_frag
.global stage1_panel_frag_end
stage1_panel_frag:
.incbin "panel.frag.dksh"
stage1_panel_frag_end:

