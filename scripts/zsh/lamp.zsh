# Completion for the lamp command (pkgs/lamp). Keep the names in sync with lamp.py.
_lamp_completion() {
  local -a commands colors
  commands=(
    'on:turn on'
    'off:turn off'
    'toggle:switch between on and off'
    'status:show the current state'
    'bright:set or adjust brightness'
    'temp:set white temperature'
    'color:set color'
  )
  colors=(red orange green blue purple pink)

  if (( CURRENT == 2 )); then
    _describe -t commands 'lamp command' commands
    _describe -t colors 'color' colors
  elif (( CURRENT == 3 )); then
    case "$words[2]" in
      bright) compadd -- 10 25 40 70 100 +10 -10 ;;
      temp) compadd -- 1700 2700 4000 6500 +400 -400 ;;
      status) compadd -- --json ;;
      color) compadd -- $colors ;;
    esac
  fi
}

compdef _lamp_completion lamp
