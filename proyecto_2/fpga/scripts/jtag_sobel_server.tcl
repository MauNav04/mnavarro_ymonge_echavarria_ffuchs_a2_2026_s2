# ============================================================================
# Proyecto Grupal 2 - Framework Experimental DLP (Sobel RGBA32)
# Archivo: fpga/scripts/jtag_sobel_server.tcl
# Descripcion:
#   Controlador Host Virtual JTAG para Intel Quartus Prime (`quartus_stp.exe`).
#   Implementa el ISA minimo de 7 instrucciones (IR de 4 bits) definido en
#   `sobel_isa_pkg.sv` y `jtag_bridge.sv`:
#     0x0 ISA_NOP        (DR   1b)
#     0x1 ISA_CONFIG     (DR  32b: {width[15:0], height[15:0]})
#     0x2 ISA_START      (DR   1b)
#     0x3 ISA_STATUS     (DR  64b: {status_reg[31:0], cycle_count[31:0]})
#     0x4 ISA_WRITE_DATA (DR 128b: 4 pixeles RGBA32 -> BRAM_IN[wr_ptr++])
#     0x5 ISA_READ_DATA  (DR 128b: 4 pixeles RGBA32 <- BRAM_OUT[rd_ptr++])
#     0xF ISA_RESET      (DR   1b)
#
# Modos de uso (Windows PowerShell):
#   1) Autoprueba rapida 4x4 directo en la DE1-SoC:
#        quartus_stp.exe -t fpga/scripts/jtag_sobel_server.tcl --selftest
#   2) Servidor TCP local para `bin\sobel_fpga.exe` (sesion JTAG persistente):
#        quartus_stp.exe -t fpga/scripts/jtag_sobel_server.tcl --port 2540
# ============================================================================

package require ::quartus::jtag

# Opcodes del ISA minimo (4 bits en Virtual IR)
set OP_NOP        0
set OP_CONFIG     1
set OP_START      2
set OP_STATUS     3
set OP_WRITE_DATA 4
set OP_READ_DATA  5
set OP_RESET      15

set INSTANCE_IDX  0

# Estado global de conexion JTAG
set g_hw_name     ""
set g_dev_name    ""
set g_is_open     0
set g_server_sock ""
set g_stop_flag   0

# ----------------------------------------------------------------------------
# Conexion y cierre persistente del dispositivo DE1-SoC (`@2: 5CSEMA5...`)
# ----------------------------------------------------------------------------
proc jtag_connect {} {
    global g_hw_name g_dev_name g_is_open

    if {$g_is_open} {
        return
    }

    set hw_list [get_hardware_names]
    set g_hw_name ""
    foreach hw $hw_list {
        if {[string match "*DE-SoC*" $hw] || [string match "USB-Blaster*" $hw]} {
            set g_hw_name $hw
            break
        }
    }

    if {$g_hw_name eq ""} {
        error "No se encontro hardware USB-Blaster / DE-SoC. Conecte y encienda la FPGA."
    }

    set dev_list [get_device_names -hardware_name $g_hw_name]
    set g_dev_name ""
    # En DE1-SoC, @1 es SOCVHPS y @2 es la FPGA Cyclone V (5CSEMA5)
    foreach dev $dev_list {
        if {[string match "@2*" $dev]} {
            set g_dev_name $dev
            break
        }
    }
    # Fallback si la cadena solo tiene 1 dispositivo
    if {$g_dev_name eq "" && [llength $dev_list] > 0} {
        set g_dev_name [lindex $dev_list 0]
    }
    if {$g_dev_name eq ""} {
        error "No se encontraron dispositivos JTAG en '$g_hw_name'."
    }

    open_device -hardware_name $g_hw_name -device_name $g_dev_name
    set g_is_open 1
    puts "\[JTAG\] Conectado a $g_hw_name | $g_dev_name"
    flush stdout
}

proc jtag_disconnect {} {
    global g_is_open
    if {$g_is_open} {
        catch {device_unlock}
        catch {close_device}
        set g_is_open 0
    }
}

# ----------------------------------------------------------------------------
# Primitivas del ISA (asumen dispositivo ya abierto y bloqueado con device_lock)
# ----------------------------------------------------------------------------
proc isa_nop_locked {} {
    global OP_NOP INSTANCE_IDX
    device_virtual_ir_shift -instance_index $INSTANCE_IDX -ir_value $OP_NOP -no_captured_ir_value
}

proc isa_reset_locked {} {
    global OP_RESET INSTANCE_IDX
    device_virtual_ir_shift -instance_index $INSTANCE_IDX -ir_value $OP_RESET -no_captured_ir_value
    device_virtual_dr_shift -instance_index $INSTANCE_IDX -length 1 -dr_value "0" -no_captured_dr_value
}

proc isa_config_locked {width height} {
    global OP_CONFIG INSTANCE_IDX
    # DR[31:16] = width, DR[15:0] = height -> exactamente 8 digitos hex
    set hex32 [format "%04X%04X" [expr {$width & 0xFFFF}] [expr {$height & 0xFFFF}]]
    device_virtual_ir_shift -instance_index $INSTANCE_IDX -ir_value $OP_CONFIG -no_captured_ir_value
    device_virtual_dr_shift -instance_index $INSTANCE_IDX -length 32 -dr_value $hex32 -value_in_hex -no_captured_dr_value
}

proc isa_start_locked {} {
    global OP_START INSTANCE_IDX
    device_virtual_ir_shift -instance_index $INSTANCE_IDX -ir_value $OP_START -no_captured_ir_value
    device_virtual_dr_shift -instance_index $INSTANCE_IDX -length 1 -dr_value "0" -no_captured_dr_value
}

# Retorna lista {status_hex status_int cycles_int}
proc isa_status_locked {} {
    global OP_STATUS INSTANCE_IDX
    device_virtual_ir_shift -instance_index $INSTANCE_IDX -ir_value $OP_STATUS -no_captured_ir_value
    set raw [device_virtual_dr_shift -instance_index $INSTANCE_IDX -length 64 -value_in_hex]
    # Normalizar a 16 digitos hex (MSB a la izquierda: [63:32]=status, [31:0]=cycles)
    set pad_len [expr {16 - [string length $raw]}]
    if {$pad_len > 0} {
        set raw "[string repeat 0 $pad_len]$raw"
    }
    set st_hex  [string range $raw 0 7]
    set cyc_hex [string range $raw 8 15]
    set st_int  [expr {"0x$st_hex"}]
    set cyc_int [expr {"0x$cyc_hex"}]
    return [list $st_hex $st_int $cyc_int]
}

# ----------------------------------------------------------------------------
# Ejecucion completa de un tile: CONFIG -> WRITE -> START -> STATUS -> READ
# ----------------------------------------------------------------------------
proc run_tile_jtag {width height wr_words} {
    global OP_WRITE_DATA OP_READ_DATA OP_STATUS INSTANCE_IDX

    set num_words [llength $wr_words]
    set expected_words [expr {(($width + 3) / 4) * $height}]
    if {$num_words != $expected_words} {
        error "Cantidad de palabras ($num_words) no coincide con ceil($width/4)*$height ($expected_words)."
    }

    device_lock -timeout 10000
    set err_msg ""
    set status_hex "00000000"
    set cycles 0
    set h2d_ms 0.0
    set d2h_ms 0.0
    set rd_words [list]

    if {[catch {
        # 1. Configurar dimensiones del tile y reiniciar punteros
        isa_config_locked $width $height

        # 2. Carga H2D en rafaga (un solo IR shift + -no_captured_dr_value para empaquetado USB)
        set t0 [clock microseconds]
        device_virtual_ir_shift -instance_index $INSTANCE_IDX -ir_value $OP_WRITE_DATA -no_captured_ir_value
        foreach w_hex $wr_words {
            device_virtual_dr_shift -instance_index $INSTANCE_IDX -length 128 -dr_value $w_hex -value_in_hex -no_captured_dr_value
        }
        # Forzar vaciado de cola USB al terminar H2D mediante ISA_START + lectura de STATUS
        isa_start_locked
        set t1 [clock microseconds]
        set h2d_ms [expr {($t1 - $t0) / 1000.0}]

        # 3. Polling ISA_STATUS hasta DONE (bit 3 = 0x08) o ERROR (bit 4 = 0x10)
        device_virtual_ir_shift -instance_index $INSTANCE_IDX -ir_value $OP_STATUS -no_captured_ir_value
        set done 0
        for {set poll 0} {$poll < 2000} {incr poll} {
            set raw [device_virtual_dr_shift -instance_index $INSTANCE_IDX -length 64 -value_in_hex]
            set pad_len [expr {16 - [string length $raw]}]
            if {$pad_len > 0} {
                set raw "[string repeat 0 $pad_len]$raw"
            }
            set status_hex [string range $raw 0 7]
            set cyc_hex    [string range $raw 8 15]
            set st_int     [expr {"0x$status_hex"}]
            set cycles     [expr {"0x$cyc_hex"}]

            if {$st_int & 0x10} {
                error "Acelerador reporto ST_ERROR (status=0x$status_hex) para tile ${width}x${height}."
            }
            if {$st_int & 0x08} {
                set done 1
                break
            }
        }
        if {!$done} {
            error "Timeout esperando ST_DONE en FPGA (ultimo status=0x$status_hex)."
        }

        # 4. Extraccion D2H desde BRAM_OUT (un solo IR shift)
        set t2 [clock microseconds]
        device_virtual_ir_shift -instance_index $INSTANCE_IDX -ir_value $OP_READ_DATA -no_captured_ir_value
        for {set i 0} {$i < $num_words} {incr i} {
            set raw [device_virtual_dr_shift -instance_index $INSTANCE_IDX -length 128 -value_in_hex]
            set pad_len [expr {32 - [string length $raw]}]
            if {$pad_len > 0} {
                set raw "[string repeat 0 $pad_len]$raw"
            }
            lappend rd_words [string toupper $raw]
        }
        set t3 [clock microseconds]
        set d2h_ms [expr {($t3 - $t2) / 1000.0}]

        # 5. Dejar TAP en reposo (ISA_NOP)
        isa_nop_locked
    } err_msg]} {
        catch {isa_nop_locked}
        catch {device_unlock}
        error $err_msg
    }

    device_unlock
    return [list $status_hex $cycles $h2d_ms $d2h_ms $rd_words]
}

# ----------------------------------------------------------------------------
# Autoprueba rapida 4x4 en hardware real (--selftest)
# ----------------------------------------------------------------------------
proc run_selftest {} {
    puts "========================================================================"
    puts " Autoprueba Virtual JTAG — Acelerador Sobel FPGA 4-Lane (DE1-SoC)"
    puts "========================================================================"

    jtag_connect

    # 1. Reset + Status inicial
    device_lock -timeout 10000
    isa_reset_locked
    lassign [isa_status_locked] st_hex st_int cyc
    isa_nop_locked
    device_unlock
    puts "\[INFO\] Tras ISA_RESET: status=0x$st_hex cycles=$cyc"
    if {!($st_int & 0x01)} {
        error "Esperado bit IDLE=1 tras ISA_RESET, obtenido status=0x$st_hex"
    }

    # 2. Patron 4x4 borde vertical: [px0=0, px1=0, px2=255, px3=255]
    #    En little-endian RGBA32: px_black = FF000000, px_white = FFFFFFFF
    #    Palabra 128b {px3, px2, px1, px0} = FFFFFFFFFFFFFFFFFF000000FF000000
    set row_hex "FFFFFFFFFFFFFFFFFF000000FF000000"
    set wr_words [list $row_hex $row_hex $row_hex $row_hex]

    lassign [run_tile_jtag 4 4 $wr_words] st_hex cycles h2d_ms d2h_ms rd_words
    puts [format "\[INFO\] Tile 4x4 completado | status=0x%s | ciclos=%d (esperado=14) | H2D=%.3f ms | D2H=%.3f ms" \
          $st_hex $cycles $h2d_ms $d2h_ms]

    # Para borde vertical 4x4 (cols 0..1=0, cols 2..3=255) con zero-padding:
    #   y=0: px0=(0,0,0,255)=FF000000, px1=(255,255,255,255)=FFFFFFFF,
    #        px2=(255,255,255,255)=FFFFFFFF, px3=(255,255,255,255)=FFFFFFFF
    #   y=1,2: px0=FF000000, px1=FFFFFFFF, px2=FFFFFFFF, px3=FFFFFFFF
    #   y=3: px0=FF000000, px1=FFFFFFFF, px2=FFFFFFFF, px3=FFFFFFFF
    set exp_row "FFFFFFFFFFFFFFFFFFFFFFFFFF000000"
    set ok 1
    for {set r 0} {$r < 4} {incr r} {
        set got [lindex $rd_words $r]
        puts "  Fila $r -> obtenido=$got | esperado=$exp_row"
        if {$got ne $exp_row} {
            set ok 0
        }
    }

    if {$cycles != 14} {
        puts "\[WARN\] Ciclos esperados=14, obtenidos=$cycles"
        set ok 0
    }

    jtag_disconnect
    if {$ok} {
        puts "\[PASS\] AUTOPRUEBA DE1-SoC EXITOSA (bit a bit exacto y 14 ciclos exactos)"
    } else {
        error "AUTOPRUEBA FALLO: revise que top.sof este programado y KEY[0] no este presionado."
    }
}

# ----------------------------------------------------------------------------
# Servidor TCP local persistente para comunicacion con `sobel_fpga.exe`
# ----------------------------------------------------------------------------
proc handle_client {sock addr port} {
    global g_hw_name g_dev_name g_stop_flag

    fconfigure $sock -buffering line -translation lf -blocking 1

    while {1} {
        if {[eof $sock]} {
            break
        }
        set n [gets $sock line]
        if {$n < 0} {
            break
        }
        set line [string trim $line]
        if {$line eq ""} {
            continue
        }

        set tokens [split $line " "]
        set cmd [string toupper [lindex $tokens 0]]

        if {$cmd eq "PING"} {
            puts $sock "PONG $g_hw_name | $g_dev_name"
        } elseif {$cmd eq "RESET"} {
            if {[catch {
                device_lock -timeout 10000
                isa_reset_locked
                isa_nop_locked
                device_unlock
            } err]} {
                catch {device_unlock}
                puts $sock "ERR $err"
            } else {
                puts $sock "OK"
            }
        } elseif {$cmd eq "STATUS"} {
            if {[catch {
                device_lock -timeout 10000
                lassign [isa_status_locked] st_hex st_int cyc
                isa_nop_locked
                device_unlock
            } err]} {
                catch {device_unlock}
                puts $sock "ERR $err"
            } else {
                puts $sock "OK $st_hex $cyc"
            }
        } elseif {$cmd eq "TILE"} {
            set w [lindex $tokens 1]
            set h [lindex $tokens 2]
            set num_words [lindex $tokens 3]
            set wr_words [list]
            set read_ok 1
            for {set i 0} {$i < $num_words} {incr i} {
                if {[gets $sock wline] < 0} {
                    set read_ok 0
                    break
                }
                lappend wr_words [string trim $wline]
            }
            if {!$read_ok} {
                puts $sock "ERR Conexion cerrada durante recepcion de palabras del tile"
                break
            }
            if {[catch {
                lassign [run_tile_jtag $w $h $wr_words] st_hex cycles h2d_ms d2h_ms rd_words
            } err]} {
                puts $sock "ERR $err"
            } else {
                puts $sock [format "OK %s %d %.6f %.6f" $st_hex $cycles $h2d_ms $d2h_ms]
                foreach out_w $rd_words {
                    puts $sock $out_w
                }
            }
        } elseif {$cmd eq "QUIT"} {
            puts $sock "BYE"
            close $sock
            set g_stop_flag 1
            return
        } else {
            puts $sock "ERR Comando desconocido: $cmd"
        }
    }

    catch {close $sock}
}

proc run_server {port} {
    global g_server_sock g_stop_flag

    jtag_connect
    set g_server_sock [socket -server handle_client -myaddr 127.0.0.1 $port]
    puts "\[SERVER\] Escuchando en 127.0.0.1:$port (READY)"
    flush stdout

    vwait g_stop_flag

    catch {close $g_server_sock}
    jtag_disconnect
    puts "\[SERVER\] Apagado correctamente."
    flush stdout
}

# ----------------------------------------------------------------------------
# Punto de entrada CLI
# ----------------------------------------------------------------------------
set mode "server"
set tcp_port 2540

set argc [llength $quartus(args)]
for {set i 0} {$i < $argc} {incr i} {
    set arg [lindex $quartus(args) $i]
    if {$arg eq "--selftest"} {
        set mode "selftest"
    } elseif {$arg eq "--port" && ($i + 1) < $argc} {
        incr i
        set tcp_port [lindex $quartus(args) $i]
    }
}

if {$mode eq "selftest"} {
    run_selftest
} else {
    run_server $tcp_port
}
