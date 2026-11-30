# moves a compiler depfile (-MD, optionally -MP) into place like `mv -f <in> <out>`, keeping only the prerequisites
# that are relative paths or lie under <src> or <build>, and none under <deps>.
#   awk -v src=<dir>/ -v build=<dir>/ -v deps=<dir>/ -f trim_depfile.awk <in> <out>

function keep(path) {
	return path !~ /^\// || (index(path, deps) != 1 && (index(path, src) == 1 || index(path, build) == 1))
}

BEGIN {
	out = ARGV[2]
	ARGC = 2
	in_rule = 1
}

# the rule itself, continued over lines ending in a backslash (one prerequisite per line from clang, several from gcc)
in_rule {
	in_rule = sub(/\\$/, "")
	for (i = 1; i <= NF; i++)
		if (rule == "")
			rule = $i
		else if (keep($i))
			rule = rule " " $i
	if (!in_rule)
		print rule > out
	next
}

# the empty rules from -MP
/:$/ && keep(substr($0, 1, length($0) - 1)) {
	print > out
}

END {
	close(out)
	system("rm -f '" ARGV[1] "'")
}
